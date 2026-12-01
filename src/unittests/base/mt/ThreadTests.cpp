/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "ThreadTests.h"

#include "arch/Arch.h"
#include "base/IJob.h"
#include "base/mt/Thread.h"
#include "base/mt/ThreadException.h"

#include <QThread>
#include <atomic>
#include <memory>

namespace {

//! Record that the thread body ran, then return normally.
class FlagJob : public IJob
{
public:
  explicit FlagJob(std::atomic<bool> &ran) : m_ran(ran)
  {
  }

  void run() override
  {
    m_ran.store(true);
  }

private:
  std::atomic<bool> &m_ran;
};

//! Terminate the thread through Thread::exit() with a known result.
class ExitJob : public IJob
{
public:
  explicit ExitJob(void *result) : m_result(result)
  {
  }

  void run() override
  {
    Thread::exit(m_result);
  }

private:
  void *m_result;
};

//! Loop on cancellation points until cancelled.
class SleepLoopJob : public IJob
{
public:
  void run() override
  {
    for (;;) {
      // Arch::sleep() is a cancellation point
      Arch::sleep(0.01);
    }
  }
};

#if defined(Q_OS_MACOS)
class WaitJob : public IJob
{
public:
  WaitJob(Thread &target, std::atomic<bool> &entered, std::atomic<bool> &ordinary, std::atomic<bool> &cancelled)
      : m_target(target),
        m_entered(entered),
        m_ordinary(ordinary),
        m_cancelled(cancelled)
  {
  }
  void run() override
  {
    m_entered.store(true);
    try {
      m_target.wait(-1.0);
      m_ordinary.store(true);
    } catch (ThreadCancelException &) {
      m_cancelled.store(true);
      throw;
    }
  }

private:
  Thread &m_target;
  std::atomic<bool> &m_entered;
  std::atomic<bool> &m_ordinary;
  std::atomic<bool> &m_cancelled;
};

class GateJob : public IJob
{
public:
  explicit GateJob(std::atomic<bool> &release) : m_release(release)
  {
  }
  void run() override
  {
    while (!m_release.load())
      Arch::sleep(0.01);
  }

private:
  std::atomic<bool> &m_release;
};

#endif

} // namespace

void ThreadTests::initTestCase()
{
  // The thread primitives reach for the ARCH singleton, which only the
  // application normally installs.
  static Arch arch;
#if defined(Q_OS_WIN)
  arch.init();
#endif
}

void ThreadTests::waitsForCompletion()
{
  std::atomic<bool> ran{false};
  Thread thread(new FlagJob(ran));

  QVERIFY(thread.wait(5.0));
  QVERIFY(ran.load());
}

void ThreadTests::exitValueIsReturnedByGetResult()
{
  int sentinel = 0;
  Thread thread(new ExitJob(&sentinel));

  QCOMPARE(thread.getResult(), static_cast<void *>(&sentinel));
}

void ThreadTests::cancelStopsAtCancellationPoint()
{
  Thread thread(new SleepLoopJob);

  // let the thread reach the sleep loop, then cancel it; it must terminate
  // through the cancellation point within the timeout
  Arch::sleep(0.05);
  thread.cancel();
  QVERIFY(thread.wait(5.0));
}

void ThreadTests::currentThreadHandleIsStable()
{
  const auto first = Thread::getCurrentThread();
  const auto second = Thread::getCurrentThread();
  QVERIFY(first == second);

  Thread other(new SleepLoopJob);
  QVERIFY(!(other == first));
  other.cancel();
  QVERIFY(other.wait(5.0));
}

#if defined(Q_OS_MACOS)
void ThreadTests::unregisteredQThreadWaitsSafely()
{
  std::atomic<bool> finishedRelease{true};
  Thread finishedTarget(new GateJob(finishedRelease));
  const bool finishedJoined = finishedTarget.wait(5.0);
  std::atomic<bool> immediateSuccess{false};
  const std::unique_ptr<QThread> finishedWait(QThread::create([&] {
    immediateSuccess.store(finishedTarget.wait(0.0));
  }));
  finishedWait->start();
  const bool finishedWaitJoined = finishedWait->wait(5000);
  finishedWait->wait();
  finishedTarget.wait();
  std::atomic<bool> release{false};
  Thread target(new GateJob(release));
  std::atomic<bool> zeroTimedOut{false};
  std::atomic<bool> timedOut{false};
  const std::unique_ptr<QThread> shortWait(QThread::create([&] {
    zeroTimedOut.store(!target.wait(0.0));
    timedOut.store(!target.wait(0.01));
  }));
  shortWait->start();
  const bool shortJoined = shortWait->wait(5000);
  release.store(true);
  shortWait->wait();
  const bool targetJoined = target.wait(5.0);
  target.wait();

  std::atomic<bool> secondRelease{false};
  Thread secondTarget(new GateJob(secondRelease));
  std::atomic<bool> completed{false};
  std::atomic<bool> sawLiveTarget{false};
  const std::unique_ptr<QThread> longWait(QThread::create([&] {
    sawLiveTarget.store(!secondTarget.wait(0.0));
    completed.store(secondTarget.wait(5.0));
  }));
  longWait->start();
  for (int i = 0; i != 100 && !sawLiveTarget.load(); ++i)
    Arch::sleep(0.01);
  const bool initiallyLive = sawLiveTarget.load();
  secondRelease.store(true);
  const bool longJoined = longWait->wait(5000);
  longWait->wait();
  const bool secondTargetJoined = secondTarget.wait(5.0);
  secondTarget.wait();
  QVERIFY(finishedJoined);
  QVERIFY(finishedWaitJoined);
  QVERIFY(immediateSuccess.load());
  QVERIFY(shortJoined);
  QVERIFY(targetJoined);
  QVERIFY(zeroTimedOut.load());
  QVERIFY(timedOut.load());
  QVERIFY(initiallyLive);
  QVERIFY(longJoined);
  QVERIFY(secondTargetJoined);
  QVERIFY(completed.load());
}

void ThreadTests::registeredWaiterCancellationStopsBeforeTarget()
{
  std::atomic<bool> release{false};
  std::atomic<bool> entered{false};
  std::atomic<bool> ordinary{false};
  std::atomic<bool> cancelled{false};
  Thread target(new GateJob(release));
  Thread waiter(new WaitJob(target, entered, ordinary, cancelled));
  for (int i = 0; i != 100 && !entered.load(); ++i)
    Arch::sleep(0.01);
  const bool enteredObserved = entered.load();
  waiter.cancel();
  const bool waiterJoined = waiter.wait(5.0);
  release.store(true);
  const bool targetJoined = target.wait(5.0);
  target.wait();
  waiter.wait();
  QVERIFY(enteredObserved);
  QVERIFY(waiterJoined);
  QVERIFY(targetJoined);
  QVERIFY(cancelled.load());
  QVERIFY(!ordinary.load());
}

void ThreadTests::registeredSelfWaitReturnsFalse()
{
  Thread current = Thread::getCurrentThread();
  QVERIFY(!current.wait(0.01));
}

#endif

QTEST_MAIN(ThreadTests)
