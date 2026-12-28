/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2004 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "net/SocketMultiplexer.h"

#include "arch/Arch.h"
#include "arch/ArchException.h"
#include "base/Log.h"
#include "base/TMethodJob.h"
#include "base/mt/CondVar.h"
#include "base/mt/Lock.h"
#include "base/mt/Mutex.h"
#include "base/mt/Thread.h"
#include "net/ISocketMultiplexerJob.h"

#include <exception>

//
// SocketMultiplexer
//

SocketMultiplexer::SocketMultiplexer()
    : m_mutex(std::make_unique<Mutex>()),
      m_jobsReady(std::make_unique<CondVar<bool>>(m_mutex.get(), false))
{
  // 启动线程
  auto tMethodJob = new TMethodJob<SocketMultiplexer>(this, &SocketMultiplexer::serviceThread);
  m_thread = std::make_unique<Thread>(tMethodJob);
}

SocketMultiplexer::~SocketMultiplexer()
{
  m_thread->cancel();
  m_thread->unblockPollSocket();
  m_thread->wait();
  // m_thread、m_jobsReady、m_mutex 都是 std::unique_ptr，会自动清理。

  // 清理任务：待移除的任务仍由 m_jobs 引用，被替换的任务则在 m_retiredJobs 中，
  // 因此下面两个循环能清理掉它们。
  for (auto &entry : m_jobs) {
    delete entry.job;
  }
  for (auto *job : m_retiredJobs) {
    delete job;
  }
}

void SocketMultiplexer::addSocket(ISocket *socket, ISocketMultiplexerJob *job)
{
  assert(socket != nullptr);
  assert(job != nullptr);

  // 唤醒正在轮询的线程
  m_thread->unblockPollSocket();

  Lock lock(m_mutex.get());

  // 重新添加套接字（socket）时，不能让之前的移除操作影响它。
  for (auto it = m_pendingRemovals.begin(); it != m_pendingRemovals.end();) {
    if (*it == socket) {
      it = m_pendingRemovals.erase(it);
    } else {
      ++it;
    }
  }

  // 检查套接字是否已存在
  for (auto &entry : m_jobs) {
    if (entry.socket == socket) {
      // 替换已有任务，不要在这里删除旧任务：
      // serviceThread 可能还在根据快照执行它，留到 updateJobState() 再删除。
      if (entry.job != job) {
        m_retiredJobs.push_back(entry.job);
        entry.job = job;
      }
      return;
    }
  }

  // 添加新的套接字和任务
  m_jobs.push_back({socket, job});

  // 通知任务已就绪
  if (!*m_jobsReady) {
    *m_jobsReady = true;
    m_jobsReady->signal();
  }
}

void SocketMultiplexer::removeSocket(ISocket *socket)
{
  assert(socket != nullptr);

  // 唤醒正在轮询的线程
  m_thread->unblockPollSocket();

  // 与每次回调的执行锁配合：移除操作返回后，任何回调都不能再访问所属对象，
  // 包括之前轮询快照中保留的任务。
  std::scoped_lock executionLock(m_executionMutex);
  Lock lock(m_mutex.get());

  // 标记为稍后移除，不要在这里删除任务，因为 serviceThread 可能还在根据快照执行它。
  // 服务线程用完后，updateJobState() 会删除它。
  for (auto &entry : m_jobs) {
    if (entry.socket == socket) {
      m_pendingRemovals.push_back(socket);
      return;
    }
  }
}

SocketMultiplexer::JobSnapshot SocketMultiplexer::buildJobSnapshot()
{
  Lock lock(m_mutex.get());

  JobSnapshot snapshot;
  snapshot.reserve(m_jobs.size());

  for (const auto &entry : m_jobs) {
    // 跳过标记为移除的任务
    if (entry.job == nullptr) {
      continue;
    }
    bool pending = false;
    for (ISocket *s : m_pendingRemovals) {
      if (s == entry.socket) {
        pending = true;
        break;
      }
    }
    if (!pending) {
      snapshot.push_back(entry);
    }
  }

  return snapshot;
}

void SocketMultiplexer::updateJobState(const std::vector<JobTransition> &transitions)
{
  Lock lock(m_mutex.get());

  // 逐项更新任务状态，不要根据快照重建 m_jobs：必须保留 addSocket() 同时添加或替换的套接字，
  // 否则全部重建会丢掉它们，导致任务泄漏。
  for (const auto &transition : transitions) {
    bool matched = false;
    for (auto it = m_jobs.begin(); it != m_jobs.end(); ++it) {
      if (it->socket != transition.socket || it->job != transition.previousJob) {
        continue;
      }
      matched = true;
      if (transition.nextJob != transition.previousJob) {
        // serviceThread 已用完 previousJob，现在可以安全删除。
        delete transition.previousJob;
        if (transition.nextJob != nullptr) {
          it->job = transition.nextJob;
        } else {
          m_jobs.erase(it);
        }
      }
      break;
    }
    if (!matched && transition.nextJob != transition.previousJob && transition.nextJob != nullptr) {
      // 此项已被同时运行的 addSocket() 替换，以 m_jobs 中的新项为准。
      // run() 创建的任务不会被使用，需要删除以免泄漏。previousJob 归
      // m_retiredJobs 或 m_pendingRemovals 管理，在下方处理。
      delete transition.nextJob;
    }
  }

  // 处理待移除的项目：删除任务并移除对应项
  for (ISocket *socket : m_pendingRemovals) {
    for (auto it = m_jobs.begin(); it != m_jobs.end();) {
      if (it->socket == socket) {
        delete it->job;
        it = m_jobs.erase(it);
      } else {
        ++it;
      }
    }
  }
  m_pendingRemovals.clear();

  // 删除被并发调用的 addSocket() 替换掉的任务
  for (auto *job : m_retiredJobs) {
    delete job;
  }
  m_retiredJobs.clear();

  // 更新就绪状态
  bool isReady = !m_jobs.empty();
  if (*m_jobsReady != isReady) {
    *m_jobsReady = isReady;
    m_jobsReady->signal();
  }
}

[[noreturn]] void SocketMultiplexer::serviceThread(const void *)
{
  std::vector<IArchNetwork::PollEntry> pfds;

  // 处理各个连接
  for (;;) {
    Thread::testCancel();

    // 等待有任务需要处理
    {
      Lock lock(m_mutex.get());
      while (!(bool)*m_jobsReady) {
        m_jobsReady->wait();
      }
    }

    // 持锁创建快照，然后释放锁再执行
    JobSnapshot snapshot = buildJobSnapshot();

    // 从快照中收集要轮询的项目
    pfds.clear();
    pfds.reserve(snapshot.size());

    for (const auto &entry : snapshot) {
      IArchNetwork::PollEntry pfd;
      pfd.m_socket = entry.job->getSocket();
      pfd.m_events = 0;
      if (entry.job->isReadable()) {
        pfd.m_events |= IArchNetwork::PollEventMask::In;
      }
      if (entry.job->isWritable()) {
        pfd.m_events |= IArchNetwork::PollEventMask::Out;
      }
      pfds.push_back(pfd);
    }

    int status;
    try {
      // 检查状态时设置有限的超时时间（秒），让服务线程在没有套接字活动时
      // 也能定期醒来处理待办任务，例如保活计时器。
      static const double kPollTimeout = 1.0;
      if (!pfds.empty()) {
        status = ARCH->pollSocket(&pfds[0], static_cast<int>(pfds.size()), kPollTimeout);
      } else {
        // 没有套接字可轮询时短暂休眠，避免空转。
        ARCH->sleep(0.1);
        status = 0;
      }
    } catch (ArchNetworkException &e) {
      LOG_WARN("error in socket multiplexer: %s", e.what());
      status = 0;
    }

    // 执行回调时不持有注册表锁，但仍保留所属对象的保护锁。
    std::vector<JobTransition> transitions;
    transitions.reserve(snapshot.size());

    if (status != 0) {
      for (size_t i = 0; i < snapshot.size() && i < pfds.size(); ++i) {
        const auto &entry = snapshot[i];
        unsigned short revents = pfds[i].m_revents;
        bool read = ((revents & int(IArchNetwork::PollEventMask::In)) != 0);
        bool write = ((revents & int(IArchNetwork::PollEventMask::Out)) != 0);
        bool error =
            ((revents & (int(IArchNetwork::PollEventMask::Error) | int(IArchNetwork::PollEventMask::Invalid))) != 0);

        std::scoped_lock executionLock(m_executionMutex);
        {
          Lock lock(m_mutex.get());
          bool active = false;
          for (const auto &current : m_jobs) {
            if (current.socket == entry.socket && current.job == entry.job) {
              active = true;
              break;
            }
          }
          for (const auto *pending : m_pendingRemovals) {
            if (pending == entry.socket) {
              active = false;
              break;
            }
          }
          if (!active) {
            continue;
          }
        }

        // 一直持有执行锁，直到回调不再使用所属对象；过期或被同时替换的快照不会执行。
        ISocketMultiplexerJob *job = entry.job;
        ISocketMultiplexerJob *newJob = job;
        try {
          newJob = job->run(read, write, error);
        } catch (const std::exception &e) {
          // 任务不能让异常传出去：这里是多路复用（一个线程同时盯着多个套接字）的服务循环，
          // 未捕获的异常会经过重新抛出异常的 Thread::threadFunc 到达 std::terminate，
          // 导致进程退出。像处理 Break 一样记录日志、丢弃该套接字的任务，继续处理其他连接。
          LOG_ERR("exception in socket job, dropping connection: %s", e.what());
          newJob = nullptr;
        } catch (...) {
          LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "unknown exception in socket job, dropping connection"));
          newJob = nullptr;
        }

        if (newJob != job) {
          transitions.push_back({entry.socket, job, newJob});
        }
      }
    }

    // 持锁更新状态
    updateJobState(transitions);
  }
}

//
// SocketMultiplexer singleton
//

SocketMultiplexer *SocketMultiplexer::getInstance()
{
  // 刻意不销毁此实例：它拥有服务线程，会一直用到进程退出。
  // C++11 局部静态变量初始化是线程安全的；以前先检查再设置的方式在首次并发使用时
  // 可能创建两个实例和两条服务线程。
  static SocketMultiplexer *s_instance = new SocketMultiplexer;
  return s_instance;
}
