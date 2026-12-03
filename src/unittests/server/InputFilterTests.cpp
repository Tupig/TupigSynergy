/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "InputFilterTests.h"

#include "base/Event.h"
#include "base/EventQueue.h"
#include "base/EventTypes.h"
#include "server/InputFilter.h"
#include "server/Server.h"

#include <memory>
#include <string>

namespace {

//! Matches only System events, activating on them.
class SystemOnlyCondition : public InputFilter::Condition
{
public:
  Condition *clone() const override
  {
    return new SystemOnlyCondition();
  }
  std::string format() const override
  {
    return "system";
  }
  InputFilter::FilterStatus match(const Event &e) override
  {
    return e.getType() == EventTypes::System ? InputFilter::FilterStatus::Activate : InputFilter::FilterStatus::NoMatch;
  }
};

//! Activates on System events and deactivates on key-down events.
class ToggleCondition : public InputFilter::Condition
{
public:
  Condition *clone() const override
  {
    return new ToggleCondition();
  }
  std::string format() const override
  {
    return "toggle";
  }
  InputFilter::FilterStatus match(const Event &e) override
  {
    if (e.getType() == EventTypes::System) {
      return InputFilter::FilterStatus::Activate;
    }
    if (e.getType() == EventTypes::KeyStateKeyDown) {
      return InputFilter::FilterStatus::Deactivate;
    }
    return InputFilter::FilterStatus::NoMatch;
  }
};

//! Counts how often it is performed.
class CountingAction : public InputFilter::Action
{
public:
  explicit CountingAction(int *counter) : m_counter(counter)
  {
  }

  Action *clone() const override
  {
    return new CountingAction(m_counter);
  }
  std::string format() const override
  {
    return "count";
  }
  void perform(const Event &) override
  {
    ++(*m_counter);
  }

private:
  int *m_counter;
};

} // namespace

void InputFilterTests::initTestCase()
{
  m_log.setFilter(LogLevel::Level::Error);
#ifdef Q_OS_WIN
  m_arch.init();
#endif
}

void InputFilterTests::ruleWithoutConditionNeverMatches()
{
  InputFilter::Rule rule;
  QVERIFY(!rule.handleEvent(Event(EventTypes::System)));
  QVERIFY(!rule.handleEvent(Event(EventTypes::KeyStateKeyDown)));
}

void InputFilterTests::conditionMatchesOnlyItsEventType()
{
  InputFilter::Rule rule{new SystemOnlyCondition()};
  QVERIFY(rule.handleEvent(Event(EventTypes::System)));
  QVERIFY(!rule.handleEvent(Event(EventTypes::KeyStateKeyDown)));
}

void InputFilterTests::activateAndDeactivateActionsRunInOrder()
{
  int activated = 0;
  int deactivated = 0;

  InputFilter::Rule rule{new ToggleCondition()};
  rule.adoptAction(new CountingAction(&activated), true);
  rule.adoptAction(new CountingAction(&deactivated), false);

  QVERIFY(rule.handleEvent(Event(EventTypes::System)));
  QCOMPARE(activated, 1);
  QCOMPARE(deactivated, 0);

  QVERIFY(rule.handleEvent(Event(EventTypes::KeyStateKeyDown)));
  QCOMPARE(activated, 1);
  QCOMPARE(deactivated, 1);

  // an unrelated event matches neither list
  QVERIFY(!rule.handleEvent(Event(EventTypes::KeyStateKeyUp)));
  QCOMPARE(activated, 1);
  QCOMPARE(deactivated, 1);
}

void InputFilterTests::addFilterRuleRegistersRule()
{
  InputFilter filter(nullptr);
  QCOMPARE(filter.getNumRules(), 0u);

  filter.addFilterRule(InputFilter::Rule{new SystemOnlyCondition()});
  QCOMPARE(filter.getNumRules(), 1u);
}

void InputFilterTests::realConditionsMatchOnlyExpectedInputs()
{
  using enum InputFilter::FilterStatus;
  using enum EventTypes;
  IPlatformScreen::ButtonInfo button{kButtonLeft, KeyModifierShift};
  InputFilter::MouseButtonCondition mouse(nullptr, button);
  const std::unique_ptr<InputFilter::Condition> mouseCopy(mouse.clone());
  QCOMPARE(mouse.getButton(), kButtonLeft);
  QCOMPARE(mouse.getMask(), KeyModifierShift);
  QCOMPARE(mouseCopy->format(), mouse.format());
  QVERIFY(mouse.format().starts_with("mousebutton("));
  QCOMPARE(mouseCopy->match(Event(PrimaryScreenButtonDown, nullptr, &button)), Activate);
  button.m_mask |= KeyModifierCapsLock | KeyModifierNumLock;
  QCOMPARE(mouse.match(Event(PrimaryScreenButtonUp, nullptr, &button)), Deactivate);
  button.m_button = kButtonRight;
  QCOMPARE(mouse.match(Event(PrimaryScreenButtonDown, nullptr, &button)), NoMatch);
  button.m_button = kButtonLeft;
  button.m_mask = KeyModifierControl;
  QCOMPARE(mouse.match(Event(PrimaryScreenButtonDown, nullptr, &button)), NoMatch);
  QCOMPARE(mouse.match(Event(System)), NoMatch);

  InputFilter::KeystrokeCondition hotkey(nullptr, IKeyState::KeyInfo::alloc('a', KeyModifierShift, 0, 1));
  const std::unique_ptr<InputFilter::Condition> hotkeyCopy(hotkey.clone());
  QCOMPARE(hotkey.getKey(), KeyID{'a'});
  QCOMPARE(hotkey.getMask(), KeyModifierShift);
  QCOMPARE(hotkeyCopy->format(), hotkey.format());
  IPlatformScreen::HotKeyInfo unrelated{73};
  QCOMPARE(hotkeyCopy->match(Event(PrimaryScreenHotkeyDown, nullptr, &unrelated)), NoMatch);
  QCOMPARE(hotkeyCopy->match(Event(PrimaryScreenHotkeyUp, nullptr, &unrelated)), NoMatch);
  QCOMPARE(hotkeyCopy->match(Event(System)), NoMatch);

  Server::ScreenConnectedInfo remote("remote");
  InputFilter::ScreenConnectedCondition named(nullptr, "remote");
  const std::unique_ptr<InputFilter::Condition> namedCopy(named.clone());
  InputFilter::ScreenConnectedCondition any(nullptr, "");
  QCOMPARE(namedCopy->format(), std::string("connect(remote)"));
  QCOMPARE(namedCopy->match(Event(ServerConnected, nullptr, &remote)), Activate);
  remote.m_screen = "other";
  QCOMPARE(named.match(Event(ServerConnected, nullptr, &remote)), NoMatch);
  QCOMPARE(any.match(Event(ServerConnected, nullptr, &remote)), Activate);
  QCOMPARE(any.match(Event(System)), NoMatch);
}

void InputFilterTests::switchAndLockActionsDeliverTheirParameters()
{
  EventQueue queue;
  int target = 0;
  using enum EventTypes;
  QStringList screens;
  QList<Direction> directions;
  QList<Server::LockCursorToScreenInfo::State> locks;
  int toggles = 0;
  queue.addHandler(ServerSwitchToScreen, &target, [&](const Event &event) {
    screens.append(QString::fromStdString(static_cast<Server::SwitchToScreenInfo *>(event.getData())->m_screen));
  });
  queue.addHandler(ServerSwitchInDirection, &target, [&](const Event &event) {
    directions.append(static_cast<Server::SwitchInDirectionInfo *>(event.getData())->m_direction);
  });
  queue.addHandler(ServerLockCursorToScreen, &target, [&](const Event &event) {
    locks.append(static_cast<Server::LockCursorToScreenInfo *>(event.getData())->m_state);
  });
  queue.addHandler(ServerToggleScreen, &target, [&](const Event &) { ++toggles; });

  Server::ScreenConnectedInfo remote("recent");
  const Event connected(ServerConnected, &target, &remote);
  const Event system(System, &target);
  InputFilter::SwitchToScreenAction fixed(&queue, "preferred");
  const std::unique_ptr<InputFilter::Action> fixedCopy(fixed.clone());
  QCOMPARE(fixedCopy->format(), std::string("switchToScreen(preferred)"));
  QCOMPARE(fixed.getScreen(), std::string("preferred"));
  fixedCopy->perform(connected);
  InputFilter::SwitchToScreenAction fallback(&queue, "");
  fallback.perform(connected);
  fallback.perform(system);
  QCOMPARE(screens, QStringList({"preferred", "recent", ""}));

  InputFilter::SwitchInDirectionAction down(&queue, Direction::Bottom);
  const std::unique_ptr<InputFilter::Action> downCopy(down.clone());
  QCOMPARE(downCopy->format(), std::string("switchInDirection(down)"));
  QCOMPARE(down.getDirection(), Direction::Bottom);
  downCopy->perform(system);
  QCOMPARE(directions, QList<Direction>{Direction::Bottom});

  InputFilter::LockCursorToScreenAction lock(&queue, InputFilter::LockCursorToScreenAction::kOn);
  const std::unique_ptr<InputFilter::Action> lockCopy(lock.clone());
  QCOMPARE(lockCopy->format(), std::string("lockCursorToScreen(on)"));
  QCOMPARE(lock.getMode(), InputFilter::LockCursorToScreenAction::kOn);
  lockCopy->perform(system);
  QCOMPARE(locks, QList<Server::LockCursorToScreenInfo::State>{Server::LockCursorToScreenInfo::kOn});

  InputFilter::SwitchToNextScreenAction next(&queue);
  const std::unique_ptr<InputFilter::Action> nextCopy(next.clone());
  QCOMPARE(nextCopy->format(), std::string("switchToNextScreen()"));
  nextCopy->perform(system);
  QCOMPARE(toggles, 1);
}

void InputFilterTests::mouseActionsDeliverModifiersBeforeTheButton()
{
  EventQueue queue;
  int target = 0;
  using enum EventTypes;
  QList<EventTypes> order;
  QList<KeyID> modifierOperations;
  const auto capture = [&](const Event &event) {
    order.append(event.getType());
    if (event.getType() == KeyStateKeyDown) {
      const auto *info = static_cast<const IKeyState::KeyInfo *>(event.getData());
      QCOMPARE(info->m_mask, KeyModifierShift);
      modifierOperations.append(info->m_key);
    } else {
      const auto *info = static_cast<const IPlatformScreen::ButtonInfo *>(event.getData());
      QCOMPARE(info->m_button, kButtonRight);
    }
  };
  for (const auto type : {KeyStateKeyDown, PrimaryScreenButtonDown, PrimaryScreenButtonUp})
    queue.addHandler(type, &target, capture);

  const Event trigger(System, &target);
  InputFilter::MouseButtonAction down(&queue, {kButtonRight, KeyModifierShift}, true);
  InputFilter::MouseButtonAction up(&queue, {kButtonRight, KeyModifierShift}, false);
  InputFilter::MouseButtonAction plain(&queue, {kButtonRight, 0}, true);
  const std::unique_ptr<InputFilter::Action> downCopy(down.clone());
  QCOMPARE(downCopy->format(), down.format());
  QVERIFY(down.format().starts_with("mouseDown("));
  QVERIFY(up.format().starts_with("mouseUp("));
  QCOMPARE(down.getInfo().m_mask, KeyModifierShift);
  QVERIFY(down.isOnPress());
  QVERIFY(!up.isOnPress());
  downCopy->perform(trigger);
  up.perform(trigger);
  plain.perform(trigger);
  QCOMPARE(
      order,
      (QList<EventTypes>{
          KeyStateKeyDown, PrimaryScreenButtonDown, KeyStateKeyDown, PrimaryScreenButtonUp, PrimaryScreenButtonDown
      })
  );
  QCOMPARE(modifierOperations, (QList<KeyID>{kKeySetModifiers, kKeyClearModifiers}));
}

QTEST_MAIN(InputFilterTests)
