/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "arch/unix/ArchMultithreadPosix.h"

#include "arch/Arch.h"
#include "arch/ArchException.h"

#include <cerrno>
#include <chrono>
#include <signal.h>
#include <sys/time.h>
#include <thread>
#include <time.h>

#define SIGWAKEUP SIGUSR1

static void setSignalSet(sigset_t *sigset)
{
  sigemptyset(sigset);
  sigaddset(sigset, SIGHUP);
  sigaddset(sigset, SIGINT);
  sigaddset(sigset, SIGTERM);
  sigaddset(sigset, SIGUSR2);
}

//
// ArchThreadImpl
//

class ArchThreadImpl
{
public:
  ArchThreadImpl() = default;

public:
  int m_refCount = 1;
  IArchMultithread::ThreadID m_id = 0;
  pthread_t m_thread;
  IArchMultithread::ThreadFunc m_func = nullptr;
  void *m_userData = nullptr;
  bool m_cancel = false;
  bool m_cancelling = false;
  bool m_exited = false;
  void *m_result = nullptr;
  void *m_networkData = nullptr;
};

//
// ArchMultithreadPosix
//

ArchMultithreadPosix *ArchMultithreadPosix::s_instance = nullptr;

ArchMultithreadPosix::ArchMultithreadPosix()
{
  assert(s_instance == nullptr);

  s_instance = this;

  // 不装信号处理器
  for (size_t i = 0; i < static_cast<size_t>(ThreadSignal::MaxSignals); ++i) {
    m_signalFunc[i] = nullptr;
    m_signalUserData[i] = nullptr;
  }

  // 给调用者（主）线程建线程对象，加进我们的列表。
  // 只有我们这一个线程，不用锁互斥量。
  m_mainThread = new ArchThreadImpl;
  m_mainThread->m_thread = pthread_self();
  insert(m_mainThread);

  // 装 SIGWAKEUP 处理器。它会让 SIGWAKEUP 打断系统调用。
  // 取消线程时用得上：线程卡在系统调用里也能立刻醒来。
  // 现在还没别的线程，用不上，但现在装了也无妨。
  struct sigaction act;
  sigemptyset(&act.sa_mask);
#if defined(SA_INTERRUPT)
  act.sa_flags = SA_INTERRUPT;
#else
  act.sa_flags = 0;
#endif
  act.sa_handler = &threadCancel;
  sigaction(SIGWAKEUP, &act, nullptr);

  // 设好想要的信号处置。放行 SIGWAKEUP，忽略 SIGPIPE
  // （EPIPE 我们自己处理）。
  sigset_t sigset;
  sigemptyset(&sigset);
  sigaddset(&sigset, SIGWAKEUP);
  pthread_sigmask(SIG_UNBLOCK, &sigset, nullptr);
  sigemptyset(&sigset);
  sigaddset(&sigset, SIGPIPE);
  pthread_sigmask(SIG_BLOCK, &sigset, nullptr);
}

ArchMultithreadPosix::~ArchMultithreadPosix()
{
  assert(s_instance != nullptr);
  s_instance = nullptr;
}

void ArchMultithreadPosix::setNetworkDataForCurrentThread(void *data)
{
  std::scoped_lock lock{m_threadMutex};
  ArchThreadImpl *thread = find(pthread_self());
  thread->m_networkData = data;
}

void *ArchMultithreadPosix::getNetworkDataForThread(ArchThread thread)
{
  std::scoped_lock lock{m_threadMutex};
  return thread->m_networkData;
}

ArchMultithreadPosix *ArchMultithreadPosix::getInstance()
{
  return s_instance;
}

ArchCond ArchMultithreadPosix::newCondVar()
{
  auto *cond = new ArchCondImpl;
  int status = pthread_cond_init(&cond->m_cond, nullptr);
  (void)status;
  assert(status == 0);
  return cond;
}

void ArchMultithreadPosix::closeCondVar(ArchCond cond)
{
  int status = pthread_cond_destroy(&cond->m_cond);
  (void)status;
  assert(status == 0);
  delete cond;
}

void ArchMultithreadPosix::signalCondVar(ArchCond cond)
{
  int status = pthread_cond_signal(&cond->m_cond);
  (void)status;
  assert(status == 0);
}

void ArchMultithreadPosix::broadcastCondVar(ArchCond cond)
{
  int status = pthread_cond_broadcast(&cond->m_cond);
  (void)status;
  assert(status == 0);
}

bool ArchMultithreadPosix::waitCondVar(ArchCond cond, ArchMutex mutex, double timeout)
{
  // 我们不用 posix 的取消机制，所以没法在等条件变量（cond var：线程间
  // 等某个条件成立的同步原语）的同时顺手被取消唤醒。只能周期性醒来
  // 检查取消标志。检查完不能直接接着等——条件可能已经变了，
  // 信号就丢了。只能返回给调用方。调用方本来就会处理虚假唤醒，
  // 所以唯一的代价是性能：我们醒得比期望的频繁得多。
  if (static const double maxCancellationLatency = 0.1; timeout < 0.0 || timeout > maxCancellationLatency) {
    timeout = maxCancellationLatency;
  }

  // 看看该不该取消这个线程
  testCancelThread();

  // 算出截止时刻
  struct timeval now;
  gettimeofday(&now, nullptr);
  struct timespec finalTime;
  finalTime.tv_sec = now.tv_sec;
  finalTime.tv_nsec = now.tv_usec * 1000;
  auto timeout_sec = (long)timeout;
  auto timeout_nsec = (long)(1.0e+9 * (timeout - timeout_sec));
  finalTime.tv_sec += timeout_sec;
  finalTime.tv_nsec += timeout_nsec;
  if (finalTime.tv_nsec >= 1000000000) {
    finalTime.tv_nsec -= 1000000000;
    finalTime.tv_sec += 1;
  }

  // 等待
  int status = pthread_cond_timedwait(&cond->m_cond, &mutex->m_mutex, &finalTime);

  // 再查一次取消
  testCancelThread();

  switch (status) {
  case 0:
    // 成功
    return true;

  case ETIMEDOUT:
    return false;

  default:
    throw std::runtime_error("condition variable wait error");
  }
}

ArchMutex ArchMultithreadPosix::newMutex()
{
  pthread_mutexattr_t attr;
  int status = pthread_mutexattr_init(&attr);
  (void)status;
  assert(status == 0);
  auto *mutex = new ArchMutexImpl;
  status = pthread_mutex_init(&mutex->m_mutex, &attr);
  (void)status;
  assert(status == 0);
  return mutex;
}

void ArchMultithreadPosix::closeMutex(ArchMutex mutex)
{
  int status = pthread_mutex_destroy(&mutex->m_mutex);
  (void)status;
  assert(status == 0);
  delete mutex;
}

void ArchMultithreadPosix::lockMutex(ArchMutex mutex)
{
  int status = pthread_mutex_lock(&mutex->m_mutex);

  switch (status) {
  case 0:
    // 成功
    return;

  case EDEADLK:
    throw std::runtime_error("lock already owned");

  case EAGAIN:
    throw std::runtime_error("too many recursive locks");

  default:
    throw std::runtime_error("unexpected lock error");
  }
}

void ArchMultithreadPosix::unlockMutex(ArchMutex mutex)
{
  // TODO: S1-1767，应该换成 C++17 的 RAII 互斥量，别用这套老掉牙的
  // pthread 接口，免得锁顺序反转（死锁的一种）。
  int status = pthread_mutex_unlock(&mutex->m_mutex);

  switch (status) {
  case 0:
    // 成功
    return;

  case EPERM:
    throw std::runtime_error("thread doesn't own a lock");

  default:
    throw std::runtime_error("unexpected lock error");
  }
}

ArchThread ArchMultithreadPosix::newThread(ThreadFunc func, void *data)
{
  assert(func != nullptr);

  // 初始化信号处理器。放这里而不是构造函数里做，是为了多线程时
  // 能避开守护化（用 fork() 那套）。建线程之前，客户端可以放心用
  // 条件变量和互斥量，也可以放心用它们唯一能碰到的线程——主线程，
  // 所以它们其实看不出区别。
  if (!m_newThreadCalled) {
    m_newThreadCalled = true;
    startSignalHandler();
  }

  // 注意：子线程会一直等到我们释放这把互斥量
  std::scoped_lock lock{m_threadMutex};

  // 给新线程建实现对象
  auto *thread = new ArchThreadImpl;
  thread->m_func = func;
  thread->m_userData = data;

  // 建线程。RedHat 7.2 smp 上 pthread_create() 传 nullptr 属性会失败，
  // 所以传一个默认属性。
  pthread_attr_t attr;
  int status = pthread_attr_init(&attr);
  if (status == 0) {
    status = pthread_create(&thread->m_thread, &attr, &ArchMultithreadPosix::threadFunc, thread);
    pthread_attr_destroy(&attr);
  }

  // 查线程起没起来
  if (status != 0) {
    // 没起来，清理掉
    delete thread;
    thread = nullptr;
  } else {
    // 加进线程列表
    insert(thread);

    // 引用计数加一，算上线程自己那一份
    refThread(thread);
  }

  return thread;
}

ArchThread ArchMultithreadPosix::newCurrentThread()
{
  std::scoped_lock lock{m_threadMutex};
  ArchThreadImpl *thread = find(pthread_self());
  assert(thread != nullptr);
  return thread;
}

void ArchMultithreadPosix::closeThread(ArchThread thread)
{
  assert(thread != nullptr);

  // 引用计数减一，没人引用了就清理线程
  if (--thread->m_refCount == 0) {
    // 分离线程（主线程除外）
    if (thread->m_func != nullptr) {
      pthread_detach(thread->m_thread);
    }

    // 从列表里移除线程
    {
      std::scoped_lock lock{m_threadMutex};
      assert(findNoRef(thread->m_thread) == thread);
      erase(thread);
    }

    // 线程用完了
    delete thread;
  }
}

ArchThread ArchMultithreadPosix::copyThread(ArchThread thread)
{
  refThread(thread);
  return thread;
}

void ArchMultithreadPosix::cancelThread(ArchThread thread)
{
  assert(thread != nullptr);

  // 线程可取消的话，设上取消和唤醒标志
  bool wakeup = false;

  {
    std::scoped_lock lock{m_threadMutex};
    if (!thread->m_exited && !thread->m_cancelling) {
      thread->m_cancel = true;
      wakeup = true;
    }
  }

  // wakeup 为 true 时，把线程从系统调用里踹出来
  if (wakeup) {
    pthread_kill(thread->m_thread, SIGWAKEUP);
  }
}

void ArchMultithreadPosix::setPriorityOfThread(ArchThread thread, int /*n*/)
{
  assert(thread != nullptr);
  (void)thread;

  // FIXME（待办）
}

void ArchMultithreadPosix::testCancelThread()
{
  // 找当前线程
  ArchThreadImpl *thread = nullptr;
  {
    std::scoped_lock lock{m_threadMutex};
    thread = findNoRef(pthread_self());
  }
  // 对该线程测试取消
  testCancelThreadImpl(thread);
}

bool ArchMultithreadPosix::wait(ArchThread target, double timeout)
{
  assert(target != nullptr);

  ArchThreadImpl *self = nullptr;
  {
    std::scoped_lock lock{m_threadMutex};
    // 找当前线程
    self = findNoRef(pthread_self());
    // 想等自己就别等了，直接忽略
    if (target == self) {
      return false;
    }
    // 给目标加引用，免得我们盯着盯着它就没了
    refThread(target);
  }

  try {
    // 不管有没有超时，先测一次
    if (self != nullptr)
      testCancelThreadImpl(self);
    if (isExitedThread(target)) {
      closeThread(target);
      return true;
    }

    // 有超时的话就边等边反复测
    if (timeout != 0.0) {
      const double start = Arch::time();
      do {
        if (self != nullptr) {
          Arch::sleep(0.05);
          testCancelThreadImpl(self);
        } else {
          // Arch::sleep 会检查取消，外部来的线程没这个机制，不能用。
          std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        if (isExitedThread(target)) {
          closeThread(target);
          return true;
        }

        // 反复等待和测试，直到超时
      } while (timeout < 0.0 || (Arch::time() - start) <= timeout);
    }

    closeThread(target);
    return false;
  } catch (...) {
    closeThread(target);
    throw;
  }
}

bool ArchMultithreadPosix::isSameThread(ArchThread thread1, ArchThread thread2)
{
  return (thread1 == thread2);
}

bool ArchMultithreadPosix::isExitedThread(ArchThread thread)
{
  std::scoped_lock lock{m_threadMutex};
  return thread->m_exited;
}

void *ArchMultithreadPosix::getResultOfThread(ArchThread thread)
{
  std::scoped_lock lock{m_threadMutex};
  return thread->m_result;
}

IArchMultithread::ThreadID ArchMultithreadPosix::getIDOfThread(ArchThread thread)
{
  return thread->m_id;
}

void ArchMultithreadPosix::setSignalHandler(ThreadSignal signal, SignalFunc func, void *userData)
{
  std::scoped_lock lock{m_threadMutex};
  const auto index = static_cast<int>(signal);
  m_signalFunc[index] = func;
  m_signalUserData[index] = userData;
}

void ArchMultithreadPosix::raiseSignal(ThreadSignal signal)
{
  using enum ThreadSignal;

  std::scoped_lock lock{m_threadMutex};
  const auto index = static_cast<int>(signal);
  if (m_signalFunc[index] != nullptr) {
    m_signalFunc[index](signal, m_signalUserData[index]);
    pthread_kill(m_mainThread->m_thread, SIGWAKEUP);
  } else if (signal == Interrupt || signal == Terminate) {
    ARCH->cancelThread(m_mainThread);
  }
}

void ArchMultithreadPosix::startSignalHandler()
{
  // 设信号掩码。主线程屏蔽这些信号，
  // 信号处理线程负责监听它们。
  sigset_t sigset;
  sigset_t oldsigset;
  setSignalSet(&sigset);
  pthread_sigmask(SIG_BLOCK, &sigset, &oldsigset);

  // 起一个线程处理 INT 和 TERM 信号。也可以改成直接捕获处理，
  // 但那样就没法取消主线程了——信号处理器里禁止调 pthread 函数。
  pthread_attr_t attr;
  int status = pthread_attr_init(&attr);
  if (status == 0) {
    status = pthread_create(&m_signalThread, &attr, &ArchMultithreadPosix::threadSignalHandler, nullptr);
    pthread_attr_destroy(&attr);
  }
  if (status != 0) {
    // 起不了等信号的线程，那就别屏蔽这些信号了。
    pthread_sigmask(SIG_UNBLOCK, &oldsigset, nullptr);
  }
}

ArchThreadImpl *ArchMultithreadPosix::find(pthread_t thread)
{
  ArchThreadImpl *impl = findNoRefOrInsert(thread);
  if (impl != nullptr) {
    refThread(impl);
  }
  return impl;
}

ArchThreadImpl *ArchMultithreadPosix::findNoRefOrInsert(pthread_t thread)
{
  ArchThreadImpl *impl = findNoRef(thread);
  if (impl == nullptr) {
    // 调用方线程不在列表里时给它建一个对象，加进列表。
    // 外来线程（比如 Qt 的线程）调进 arch 层时会出现这种情况。
    impl = new ArchThreadImpl;
    impl->m_thread = thread;
    insert(impl);
  }
  return impl;
}

ArchThreadImpl *ArchMultithreadPosix::findNoRef(pthread_t thread)
{
  // 线性搜索
  for (ThreadList::const_iterator index = m_threadList.begin(); index != m_threadList.end(); ++index) {
    if ((*index)->m_thread == thread) {
      return *index;
    }
  }
  return nullptr;
}

void ArchMultithreadPosix::insert(ArchThreadImpl *thread)
{
  assert(thread != nullptr);

  // 线程不该已经在列表里
  assert(findNoRef(thread->m_thread) == nullptr);

  // 设线程 ID。m_nextID 回绕到 0 导致 ID 重复的事不用担心——
  // Synergy 能连续跑那么久，概率小到可以忽略。
  thread->m_id = ++m_nextID;

  // 追加到列表
  m_threadList.push_back(thread);
}

void ArchMultithreadPosix::erase(const ArchThreadImpl *thread)
{
  for (auto index = m_threadList.begin(); index != m_threadList.end(); ++index) {
    if (*index == thread) {
      m_threadList.erase(index);
      break;
    }
  }
}

void ArchMultithreadPosix::refThread(ArchThreadImpl *thread)
{
  assert(thread != nullptr);
  assert(findNoRef(thread->m_thread) != nullptr);
  ++thread->m_refCount;
}

void ArchMultithreadPosix::testCancelThreadImpl(ArchThreadImpl *thread)
{
  assert(thread != nullptr);

  // 更新取消状态
  std::scoped_lock lock{m_threadMutex};
  bool cancel = false;
  if (thread->m_cancel && !thread->m_cancelling) {
    thread->m_cancelling = true;
    thread->m_cancel = false;
    cancel = true;
  }

  // 要取消的话就让线程的调用栈展开（异常方式退出）
  if (cancel) {
    throw ThreadCancelException();
  }
}

void *ArchMultithreadPosix::threadFunc(void *vrep)
{
  // 拿线程对象
  auto *thread = static_cast<ArchThreadImpl *>(vrep);

  // 设置 pthreads
  pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, nullptr);
  pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, nullptr);

  // 跑线程
  s_instance->doThreadFunc(thread);

  // 结束线程
  return nullptr;
}

void ArchMultithreadPosix::doThreadFunc(ArchThread thread)
{
  // 默认优先级略低于正常
  setPriorityOfThread(thread, 1);

  // 等父线程把本对象初始化完
  {
    std::scoped_lock lock{m_threadMutex};
  }

  void *result = nullptr;
  try {
    // 干活
    result = (*thread->m_func)(thread->m_userData);
  }

  catch (ThreadCancelException &) {
    // 客户端调了 cancel()
    // 设基础值
    result = nullptr;
  } catch (...) {
    // 注意 -- 别在这里 catch (...)，会把真正的 bug 掩盖掉
    {
      std::scoped_lock lock{m_threadMutex};
      thread->m_exited = true;
    }
    closeThread(thread);
    throw;
  }

  // 线程已退出
  {
    std::scoped_lock lock{m_threadMutex};
    thread->m_result = result;
    thread->m_exited = true;
  }

  // 线程用完了
  closeThread(thread);
}

void ArchMultithreadPosix::threadCancel(int)
{
  // 什么都不做
}

void *ArchMultithreadPosix::threadSignalHandler(void *)
{
  // 自我分离
  pthread_detach(pthread_self());

  // 把信号加进掩码
  sigset_t sigset;
  setSignalSet(&sigset);

  // SIGABRT 也要等。linux（别的平台？）上，assert 触发会把其它线程
  // 全带走，但这个线程（进程）只要没在等 SIGABRT 就会赖着不走——
  // 我们监听的 socket 那些资源就永远不释放，直到把这条残留线程杀掉。
  // 为什么 sigwait() 能让线程免于被杀，我想不通。注意收到 SIGABRT 时
  // sigwait() 其实不会返回，而且不知为何我们不用屏蔽 SIGABRT。
  sigaddset(&sigset, SIGABRT);

  // 循环靠 sigwait() 里的线程取消退出
  for (;;) {
    // 等信号
    int signal = 0;
    sigwait(&sigset, &signal);

    // 能走到这里说明信号来了
    switch (signal) {
      using enum ThreadSignal;
    case SIGINT:
      ARCH->raiseSignal(Interrupt);
      break;

    case SIGTERM:
      ARCH->raiseSignal(Terminate);
      break;

    case SIGHUP:
      ARCH->raiseSignal(Hangup);
      break;

    case SIGUSR2:
      ARCH->raiseSignal(User);
      break;

    default:
      // 不管
      break;
    }
  }

  return nullptr;
}
