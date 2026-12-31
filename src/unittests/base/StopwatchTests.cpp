/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "base/Stopwatch.h"

#include <QTest>
#include <chrono>
#include <thread>

class StopwatchTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void elapsedTimeGrows();
  void stopFreezesElapsedTime();
  void startResumesElapsedTime();
  void resetReturnsElapsedTimeAndRestarts();
};

void StopwatchTests::elapsedTimeGrows()
{
  Stopwatch stopwatch;
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  QVERIFY(stopwatch.getTime() >= 0.03);
}

void StopwatchTests::stopFreezesElapsedTime()
{
  Stopwatch stopwatch;
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  stopwatch.stop();
  const auto frozen = stopwatch.getTime();
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  QCOMPARE(stopwatch.getTime(), frozen);
  QVERIFY(stopwatch.isStopped());
}

void StopwatchTests::startResumesElapsedTime()
{
  Stopwatch stopwatch;
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  stopwatch.stop();
  const auto frozen = stopwatch.getTime();
  stopwatch.start();
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  QVERIFY(!stopwatch.isStopped());
  QVERIFY(stopwatch.getTime() > frozen);
}

void StopwatchTests::resetReturnsElapsedTimeAndRestarts()
{
  Stopwatch stopwatch;
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  const auto beforeReset = stopwatch.reset();
  QVERIFY(beforeReset >= 0.03);
  QVERIFY(stopwatch.getTime() < beforeReset);
}

QTEST_GUILESS_MAIN(StopwatchTests)
#include "StopwatchTests.moc"
