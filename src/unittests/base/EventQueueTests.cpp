/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "EventQueueTests.h"

#include "arch/Arch.h"
#include "base/EventQueue.h"
#include "base/IEventQueueBuffer.h"
#include "base/Log.h"
#include "common/ExitCodes.h"

#include <QElapsedTimer>

namespace {
class EmptyReadThenSystemEvent : public IEventQueueBuffer
{
public:
  explicit EmptyReadThenSystemEvent(void *target) : m_target(target)
  {
  }

  void init() override
  {
  }

  void waitForEvent(double) override
  {
  }

  Type getEvent(Event &event, uint32_t &) override
  {
    if (m_reads++ == 0) {
      return Type::Unknown;
    }
    event = Event(EventTypes::System, m_target);
    return Type::System;
  }

  bool addEvent(uint32_t) override
  {
    return false;
  }

  bool isEmpty() const override
  {
    return m_reads >= 2;
  }

private:
  void *m_target;
  unsigned m_reads = 0;
};

class CountingEventData : public EventData
{
public:
  explicit CountingEventData(int &destroyed) : m_destroyed(destroyed)
  {
  }
  ~CountingEventData() override
  {
    ++m_destroyed;
  }

private:
  int &m_destroyed;
};

class CountingExitEventData : public ExitEventData
{
public:
  CountingExitEventData(int exitCode, int &destroyed) : ExitEventData(exitCode), m_destroyed(destroyed)
  {
  }
  ~CountingExitEventData() override
  {
    ++m_destroyed;
  }

private:
  int &m_destroyed;
};
} // namespace

void EventQueueTests::initTestCase()
{
  // The event queue reaches for the ARCH singleton (signal handlers), which
  // only the application normally installs.
  static Arch arch;
  // loop() logs through the CLOG singleton; without a Log instance the logging
  // macros dereference a null pointer in release builds.
  static Log log;
#if defined(Q_OS_WIN)
  arch.init();
#endif
}

void EventQueueTests::oneShotTimerFiresOnce()
{
  EventQueue events;
  int fired = 0;

  EventQueueTimer *timer = events.newOneShotTimer(0.05, nullptr);
  events.addHandler(EventTypes::Timer, timer, [&fired](const auto &) { ++fired; });

  Event event;
  QVERIFY(events.getEvent(event, 2.0));
  QCOMPARE(event.getType(), EventTypes::Timer);
  QVERIFY(events.dispatchEvent(event));
  Event::deleteData(event);
  QCOMPARE(fired, 1);

  // a one-shot timer must not fire a second time
  Event waitForSecond;
  QVERIFY(!events.getEvent(waitForSecond, 0.2));
  QCOMPARE(fired, 1);
  events.deleteTimer(timer);
}

void EventQueueTests::retriesEmptyRead_data()
{
  QTest::addColumn<double>("timeout");
  QTest::newRow("bounded") << 1.0;
  QTest::newRow("blocking") << -1.0;
}

void EventQueueTests::retriesEmptyRead()
{
  QFETCH(double, timeout);
  EventQueue events;
  int target = 0;
  events.adoptBuffer(new EmptyReadThenSystemEvent(&target));
  Event event;
  QVERIFY(events.getEvent(event, timeout));
  QCOMPARE(event.getType(), EventTypes::System);
  QCOMPARE(event.getTarget(), static_cast<void *>(&target));
  QVERIFY(!events.getEvent(event, 0.0));
}

void EventQueueTests::postedEventIsDispatched()
{
  EventQueue events;
  bool handled = false;
  int target = 0;

  events.addHandler(EventTypes::ScreenSuspend, &target, [&handled](const auto &) { handled = true; });

  // dispatch directly: addEvent() only reaches the buffer once loop() runs
  // (the queue drains its pre-loop pending list there), so a dispatch event
  // is the contract under test here.
  const Event event(EventTypes::ScreenSuspend, &target);
  QCOMPARE(event.getType(), EventTypes::ScreenSuspend);
  QVERIFY(events.dispatchEvent(event));
  QVERIFY(handled);
}

void EventQueueTests::removedHandlerStopsDispatch()
{
  EventQueue events;
  bool handled = false;
  int target = 0;

  events.addHandler(EventTypes::ScreenSuspend, &target, [&handled](const auto &) { handled = true; });
  events.removeHandler(EventTypes::ScreenSuspend, &target);

  const Event event(EventTypes::ScreenSuspend, &target);
  QVERIFY(!events.dispatchEvent(event));
  QVERIFY(!handled);
}

void EventQueueTests::deletedTimerDoesNotFire()
{
  EventQueue events;
  int fired = 0;

  EventQueueTimer *timer = events.newOneShotTimer(0.05, nullptr);
  events.addHandler(EventTypes::Timer, timer, [&fired](const auto &) { ++fired; });
  events.deleteTimer(timer);

  Event event;
  QVERIFY(!events.getEvent(event, 0.3));
  QCOMPARE(fired, 0);
}

void EventQueueTests::waitForReadyAfterLoopStarted()
{
  EventQueue events;

  // Queue Quit before the loop starts: loop() signals readiness, drains the
  // pending event and returns, so the wakeup predates waitForReady(). The old
  // implementation treated CondVar::wait()'s return value as the predicate and
  // lost this wakeup, blocking until the 10 second deadline.
  events.addEvent(Event(EventTypes::Quit));
  events.loop();

  QElapsedTimer timer;
  timer.start();
  events.waitForReady();
  QVERIFY2(timer.elapsed() < 2000, "waitForReady lost the ready signal");
}

void EventQueueTests::pendingOwnedPayloadIsReleasedWhenQueueNeverStarts()
{
  int destroyed = 0;
  {
    EventQueue events;
    events.addEvent(Event(EventTypes::ScreenSuspend, nullptr, new CountingEventData(destroyed)));
  }
  QCOMPARE(destroyed, 1);
}

void EventQueueTests::quitPayloadIsReleased()
{
  int destroyed = 0;
  {
    EventQueue events;
    events.addEvent(Event(EventTypes::Quit, nullptr, new CountingExitEventData(37, destroyed)));
    QCOMPARE(events.loop(), 37);
  }
  QCOMPARE(destroyed, 1);
}

void EventQueueTests::ownedPayloadQueuedAfterQuitIsReleased()
{
  int destroyed = 0;
  {
    EventQueue events;
    events.addEvent(Event(EventTypes::Quit));
    events.addEvent(Event(EventTypes::ScreenSuspend, nullptr, new CountingEventData(destroyed)));
    QCOMPARE(events.loop(), s_exitSuccess);
  }
  QCOMPARE(destroyed, 1);
}

void EventQueueTests::borrowedPayloadSurvivesQueueDestruction()
{
  int destroyed = 0;
  auto *payload = new CountingEventData(destroyed);
  {
    EventQueue events;
    events.addEvent(Event(EventTypes::ScreenSuspend, nullptr, payload, Event::EventFlags::DontFreeData));
  }
  QCOMPARE(destroyed, 0);
  delete payload;
  QCOMPARE(destroyed, 1);
}

QTEST_MAIN(EventQueueTests)
