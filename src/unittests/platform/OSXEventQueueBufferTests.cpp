/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "OSXEventQueueBuffer.h"

#include "base/Event.h"
#include "base/Log.h"

#include <QTest>

#include <chrono>
#include <future>
#include <thread>

using namespace std::chrono_literals;

class OSXEventQueueBufferTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void deliversPendingIdsInOrder()
  {
    OSXEventQueueBuffer queue(nullptr);
    queue.init();
    Event event;
    uint32_t id = 99;

    QVERIFY(queue.isEmpty());
    QCOMPARE(queue.getEvent(event, id), IEventQueueBuffer::Type::Unknown);
    QCOMPARE(id, 99u);

    QVERIFY(queue.addEvent(42));
    QVERIFY(queue.addEvent(17));
    QVERIFY(!queue.isEmpty());
    queue.waitForEvent(0.0);
    QCOMPARE(queue.getEvent(event, id), IEventQueueBuffer::Type::User);
    QCOMPARE(id, 42u);
    QCOMPARE(queue.getEvent(event, id), IEventQueueBuffer::Type::User);
    QCOMPARE(id, 17u);
    QVERIFY(queue.isEmpty());
  }

  void waitsForAnEmptyQueueToTimeOut()
  {
    OSXEventQueueBuffer queue(nullptr);
    const auto start = std::chrono::steady_clock::now();
    queue.waitForEvent(0.025);
    QVERIFY(std::chrono::steady_clock::now() - start >= 20ms);
    QVERIFY(queue.isEmpty());
  }

  void wakesWhenAProducerAddsAnId()
  {
    OSXEventQueueBuffer queue(nullptr);
    std::promise<void> waiting;
    std::promise<uint32_t> delivered;
    auto started = waiting.get_future();
    auto received = delivered.get_future();
    {
      const std::jthread consumer([&] {
        waiting.set_value();
        queue.waitForEvent(-1.0);
        Event event;
        uint32_t id = 0;
        if (queue.getEvent(event, id) == IEventQueueBuffer::Type::User)
          delivered.set_value(id);
        else
          delivered.set_value(0);
      });
      started.wait();
      const auto before = received.wait_for(20ms);
      const bool added = queue.addEvent(71);
      const auto after = received.wait_for(2s);
      QCOMPARE(before, std::future_status::timeout);
      QVERIFY(added);
      QCOMPARE(after, std::future_status::ready);
      QCOMPARE(received.get(), 71u);
    }
    QVERIFY(queue.isEmpty());
  }

private:
  Log m_log;
};

QTEST_APPLESS_MAIN(OSXEventQueueBufferTests)
#include "OSXEventQueueBufferTests.moc"
