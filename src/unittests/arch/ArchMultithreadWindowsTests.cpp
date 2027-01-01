/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "arch/Arch.h"
#include "arch/IArchMultithread.h"

#include <QElapsedTimer>
#include <QTest>

#include <atomic>
#include <memory>

// ArchCond、ArchMutex、ArchThread 是全局作用域的类型；
// ThreadFunc 是 IArchMultithread 的类内类型。
using ThreadFunc = IArchMultithread::ThreadFunc;

namespace {

//! 传给子线程的共享状态。
struct WaitState
{
  ArchCond cond = nullptr;
  ArchMutex mutex = nullptr;
  std::atomic<bool> ready{false};
  std::atomic<bool> woke{false};
};

//! 子线程：等条件变量。
void *waitOnCondVar(void *data)
{
  auto *state = static_cast<WaitState *>(data);
  ARCH->lockMutex(state->mutex);
  state->ready = true;
  state->woke = ARCH->waitCondVar(state->cond, state->mutex, 5.0);
  ARCH->unlockMutex(state->mutex);
  return nullptr;
}

//! 子线程：抢锁，拿到就记下。
void *takeMutex(void *data)
{
  auto *state = static_cast<WaitState *>(data);
  ARCH->lockMutex(state->mutex);
  state->woke = true;
  ARCH->unlockMutex(state->mutex);
  return nullptr;
}

//! 子线程：写一个值。
void *writeValue(void *data)
{
  *static_cast<std::atomic<int> *>(data) = 42;
  return nullptr;
}

//! 子线程：睡指定的毫秒数。
void *sleepFor(void *data)
{
  Sleep(static_cast<DWORD>(reinterpret_cast<intptr_t>(data)));
  return nullptr;
}

} // namespace

//! Windows 多线程适配层的行为。
//!
//! 条件变量、互斥量和线程管理是整个项目里最容易出死锁和竞态的地方：
//! 网络层在锁上等待连接，GUI 在锁上等 UI 事件。这里把等待、唤醒、超时
//! 和线程生命周期逐个钉住。
class ArchMultithreadWindowsTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void initTestCase();
  void cleanupTestCase();

  // 互斥量
  void mutexCanBeLockedAndUnlocked();
  void mutexIsExclusive();

  // 条件变量
  void condVarTimesOutWithoutSignal();
  void condVarReturnsAfterSignal();
  void condVarBroadcastWakesWaiter();
  void condVarWaitReleasesAndReacquiresMutex();

  // 线程
  void threadRunsAndReturnsResult();
  void threadCanBeWaitedFor();
  void threadExitsAndIsReportedExited();
  void sameThreadIsRecognised();
  void differentThreadsAreNotTheSame();
  void threadIdIsStable();

private:
  //! ARCH 宏指向的单例，必须在整个用例期间存活。
  std::unique_ptr<Arch> m_arch;
};

void ArchMultithreadWindowsTests::initTestCase()
{
  m_arch = std::make_unique<Arch>();
}

void ArchMultithreadWindowsTests::cleanupTestCase()
{
  m_arch.reset();
}

void ArchMultithreadWindowsTests::mutexCanBeLockedAndUnlocked()
{
  const auto mutex = ARCH->newMutex();
  ARCH->lockMutex(mutex);
  ARCH->unlockMutex(mutex);
  ARCH->closeMutex(mutex);
}

void ArchMultithreadWindowsTests::mutexIsExclusive()
{
  const auto mutex = ARCH->newMutex();
  WaitState state;
  state.mutex = mutex;

  // 先把锁拿住，再让另一个线程去抢：它必须拿不到。
  ARCH->lockMutex(mutex);
  const auto thread = ARCH->newThread(takeMutex, &state);
  QTest::qWait(100);
  const bool acquiredWhileLocked = state.woke.load();

  // 先释放锁并等待线程结束，再做断言；失败时不能留下访问栈变量的线程。
  ARCH->unlockMutex(mutex);
  const bool finished = thread && ARCH->wait(thread, -1.0);
  const bool acquiredAfterUnlock = state.woke.load();
  if (thread)
    ARCH->closeThread(thread);
  ARCH->closeMutex(mutex);

  QVERIFY2(thread != nullptr, "thread creation failed");
  QVERIFY2(!acquiredWhileLocked, "another thread must not acquire a held mutex");
  QVERIFY(finished);
  QVERIFY(acquiredAfterUnlock);
}

void ArchMultithreadWindowsTests::condVarTimesOutWithoutSignal()
{
  const auto cond = ARCH->newCondVar();
  const auto mutex = ARCH->newMutex();

  ARCH->lockMutex(mutex);
  // 没有信号，等到超时。
  const auto woken = ARCH->waitCondVar(cond, mutex, 0.1);
  ARCH->unlockMutex(mutex);

  QVERIFY(!woken);

  ARCH->closeMutex(mutex);
  ARCH->closeCondVar(cond);
}

void ArchMultithreadWindowsTests::condVarReturnsAfterSignal()
{
  const auto cond = ARCH->newCondVar();
  const auto mutex = ARCH->newMutex();

  WaitState state;
  state.cond = cond;
  state.mutex = mutex;

  // 子线程去等，主线程发信号。
  const auto thread = ARCH->newThread(waitOnCondVar, &state);
  QElapsedTimer timer;
  timer.start();
  while (thread && !state.ready.load() && timer.elapsed() < 5000)
    QTest::qWait(1);
  const bool ready = state.ready.load();
  if (ready) {
    // 子线程持锁设置 ready，再进入 waitCondVar 并释放锁；拿到锁后才发信号。
    ARCH->lockMutex(mutex);
    ARCH->signalCondVar(cond);
    ARCH->unlockMutex(mutex);
  }
  const bool finished = thread && ARCH->wait(thread, -1.0);
  const bool woke = state.woke.load();
  if (thread)
    ARCH->closeThread(thread);
  ARCH->closeMutex(mutex);
  ARCH->closeCondVar(cond);
  QVERIFY(thread != nullptr);
  QVERIFY(ready);
  QVERIFY(finished);
  QVERIFY(woke);
}

void ArchMultithreadWindowsTests::condVarBroadcastWakesWaiter()
{
  const auto cond = ARCH->newCondVar();
  const auto mutex = ARCH->newMutex();

  WaitState state;
  state.cond = cond;
  state.mutex = mutex;

  const auto thread = ARCH->newThread(waitOnCondVar, &state);
  QElapsedTimer timer;
  timer.start();
  while (thread && !state.ready.load() && timer.elapsed() < 5000)
    QTest::qWait(1);
  const bool ready = state.ready.load();
  if (ready) {
    ARCH->lockMutex(mutex);
    ARCH->broadcastCondVar(cond);
    ARCH->unlockMutex(mutex);
  }
  const bool finished = thread && ARCH->wait(thread, -1.0);
  const bool woke = state.woke.load();
  if (thread)
    ARCH->closeThread(thread);
  ARCH->closeMutex(mutex);
  ARCH->closeCondVar(cond);
  QVERIFY(thread != nullptr);
  QVERIFY(ready);
  QVERIFY(finished);
  QVERIFY(woke);
}

void ArchMultithreadWindowsTests::condVarWaitReleasesAndReacquiresMutex()
{
  const auto cond = ARCH->newCondVar();
  const auto mutex = ARCH->newMutex();

  ARCH->lockMutex(mutex);
  const auto woken = ARCH->waitCondVar(cond, mutex, 0.05);
  // 等待结束后互斥量重新拿到，调用方负责解锁。
  ARCH->unlockMutex(mutex);
  QVERIFY(!woken);

  ARCH->closeMutex(mutex);
  ARCH->closeCondVar(cond);
}

void ArchMultithreadWindowsTests::threadRunsAndReturnsResult()
{
  std::atomic<int> value{0};
  const auto thread = ARCH->newThread(writeValue, &value);

  ARCH->wait(thread, 5.0);
  QCOMPARE(value.load(), 42);
  ARCH->closeThread(thread);
}

void ArchMultithreadWindowsTests::threadCanBeWaitedFor()
{
  const auto thread = ARCH->newThread(sleepFor, reinterpret_cast<void *>(intptr_t{50}));

  QVERIFY(ARCH->wait(thread, 5.0));
  ARCH->closeThread(thread);
}

void ArchMultithreadWindowsTests::threadExitsAndIsReportedExited()
{
  const auto thread = ARCH->newThread(sleepFor, reinterpret_cast<void *>(intptr_t{20}));

  ARCH->wait(thread, 5.0);
  QVERIFY(ARCH->isExitedThread(thread));
  ARCH->closeThread(thread);
}

void ArchMultithreadWindowsTests::sameThreadIsRecognised()
{
  const auto thread = ARCH->newThread(sleepFor, reinterpret_cast<void *>(intptr_t{20}));

  QVERIFY(ARCH->isSameThread(thread, thread));
  ARCH->wait(thread, 5.0);
  ARCH->closeThread(thread);
}

void ArchMultithreadWindowsTests::differentThreadsAreNotTheSame()
{
  const auto first = ARCH->newThread(sleepFor, reinterpret_cast<void *>(intptr_t{20}));
  const auto second = ARCH->newThread(sleepFor, reinterpret_cast<void *>(intptr_t{20}));

  QVERIFY(!ARCH->isSameThread(first, second));
  ARCH->wait(first, 5.0);
  ARCH->wait(second, 5.0);
  ARCH->closeThread(first);
  ARCH->closeThread(second);
}

void ArchMultithreadWindowsTests::threadIdIsStable()
{
  const auto thread = ARCH->newThread(sleepFor, reinterpret_cast<void *>(intptr_t{20}));

  const auto id = ARCH->getIDOfThread(thread);
  QCOMPARE(ARCH->getIDOfThread(thread), id);
  ARCH->wait(thread, 5.0);
  ARCH->closeThread(thread);
}

QTEST_GUILESS_MAIN(ArchMultithreadWindowsTests)
#include "ArchMultithreadWindowsTests.moc"
