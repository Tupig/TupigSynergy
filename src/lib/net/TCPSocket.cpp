/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "net/TCPSocket.h"

#include "arch/Arch.h"
#include "arch/ArchException.h"
#include "base/IEventQueue.h"
#include "base/Log.h"
#include "base/Stopwatch.h"
#include "base/mt/Lock.h"
#include "net/NetworkAddress.h"
#include "net/SocketException.h"
#include "net/SocketMultiplexer.h"
#include "net/TSocketMultiplexerMethodJob.h"

#include <cstdlib>
#include <cstring>
#include <memory>

//
// TCPSocket
//

TCPSocket::TCPSocket(IEventQueue *events, SocketMultiplexer *socketMultiplexer, IArchNetwork::AddressFamily family)
    : IDataSocket(events),
      m_events(events),
      m_flushed(&m_mutex, true),
      m_socketMultiplexer(socketMultiplexer)
{
  try {
    m_socket = ARCH->newSocket(family, IArchNetwork::SocketType::Stream);
  } catch (const ArchNetworkException &e) {
    throw SocketCreateException(e.what());
  }

  LOG_DEBUG("opening new socket: %08X", m_socket);

  init();
}

TCPSocket::TCPSocket(IEventQueue *events, SocketMultiplexer *socketMultiplexer, ArchSocket socket)
    : IDataSocket(events),
      m_socket(socket),
      m_events(events),
      m_flushed(&m_mutex, true),
      m_socketMultiplexer(socketMultiplexer)
{
  assert(m_socket != nullptr);

  LOG_DEBUG("opening new socket: %08X", m_socket);

  // 套接字（socket）初始处于连接状态
  init();
  onConnected();
  setJob(newJob());
}

TCPSocket::~TCPSocket()
{
  try {
    // 注意：在析构函数中调用虚函数非常危险
    close();
  } catch (...) {
    LOG_DEBUG("error while TCP socket destruction");
  }
}

void TCPSocket::bind(const NetworkAddress &addr)
{
  try {
    ARCH->bindSocket(m_socket, addr.getAddress());
  } catch (const ArchNetworkAddressInUseException &e) {
    throw SocketAddressInUseException(e.what());
  } catch (const ArchNetworkException &e) {
    throw SocketBindException(e.what());
  }
}

void TCPSocket::close()
{
  LOG_DEBUG("closing socket: %08X", m_socket);

  // 从多路复用器中移除自身（多路复用：一个线程同时盯着多个套接字）
  setJob(nullptr);

  Lock lock(&m_mutex);

  // 清空缓冲并进入断开状态
  if (m_connected) {
    sendEvent(EventTypes::SocketDisconnected);
  }
  onDisconnected();

  // 关闭套接字
  if (m_socket != nullptr) {
    ArchSocket socket = m_socket;
    m_socket = nullptr;
    try {
      ARCH->closeSocket(socket);
    } catch (const ArchNetworkException &e) {
      // 忽略错误，这里没有更多办法
      LOG_WARN("error closing socket: %s", e.what());
    }
  }
}

void *TCPSocket::getEventTarget() const
{
  return const_cast<void *>(static_cast<const void *>(this));
}

uint32_t TCPSocket::read(void *buffer, uint32_t n)
{
  bool rearmRead = false;
  {
    Lock lock(&m_mutex);

    // 直接从输入缓冲复制数据
    if (uint32_t size = m_inputBuffer.getSize(); n > size) {
      n = size;
    }
    if (buffer != nullptr && n != 0) {
      memcpy(buffer, m_inputBuffer.peek(n), n);
    }
    m_inputBuffer.pop(n);

    // 缓冲降到低水位以下时，重新启用可读状态轮询
    if (m_readPaused && m_inputBuffer.getSize() <= s_inputBufferHighWater / 2) {
      m_readPaused = false;
      rearmRead = true;
    }

    // 如果没有剩余数据且不能读写，发送断开连接事件
    if (n > 0 && m_inputBuffer.getSize() == 0 && !m_readable && !m_writable) {
      sendEvent(EventTypes::SocketDisconnected);
      m_connected = false;
    }
  }

  if (rearmRead) {
    // newJob()/setJob() 在此套接字的互斥锁外运行，见 write()
    setJob(newJob());
  }

  return n;
}

void TCPSocket::write(const void *buffer, uint32_t n)
{
  bool wasEmpty;
  {
    Lock lock(&m_mutex);

    // 输出不能已关闭
    if (!m_writable) {
      sendEvent(EventTypes::StreamOutputError);
      return;
    }

    // 忽略空写入
    if (n == 0) {
      return;
    }

    // 将数据复制到输出缓冲
    wasEmpty = (m_outputBuffer.getSize() == 0);
    m_outputBuffer.write(buffer, n);

    // 有数据需要写入
    m_flushed = false;
  }

  // 确保正在等待写入
  if (wasEmpty) {
    setJob(newJob());
  }
}

void TCPSocket::flush()
{
  Lock lock(&m_mutex);
  static const double kFlushTimeout = 10.0;
  Stopwatch timer(true);
  while (m_flushed == false) {
    double remaining = kFlushTimeout - timer.getTime();
    if (remaining <= 0.0) {
      LOG_WARN("socket flush timed out after %.1f seconds", kFlushTimeout);
      break;
    }
    m_flushed.wait(remaining);
  }
}

void TCPSocket::shutdownInput()
{
  bool useNewJob = false;
  {
    Lock lock(&m_mutex);

    // 关闭套接字读取
    try {
      ARCH->closeSocketForRead(m_socket);
    } catch (const ArchNetworkException &e) {
      // 忽略错误，这里没有更多办法
      LOG_WARN("error closing socket: %s", e.what());
    }

    // 关闭缓冲读取
    if (m_readable) {
      sendEvent(EventTypes::StreamInputShutdown);
      onInputShutdown();
      useNewJob = true;
    }
  }
  if (useNewJob) {
    setJob(newJob());
  }
}

void TCPSocket::shutdownOutput()
{
  bool useNewJob = false;
  {
    Lock lock(&m_mutex);

    // 关闭套接字写入
    try {
      ARCH->closeSocketForWrite(m_socket);
    } catch (const ArchNetworkException &e) {
      // 忽略错误，这里没有更多办法
      LOG_WARN("error closing socket: %s", e.what());
    }

    // 关闭缓冲写入
    if (m_writable) {
      sendEvent(EventTypes::StreamOutputShutdown);
      onOutputShutdown();
      useNewJob = true;
    }
  }
  if (useNewJob) {
    setJob(newJob());
  }
}

bool TCPSocket::isReady() const
{
  Lock lock(&m_mutex);
  return (m_inputBuffer.getSize() > 0);
}

bool TCPSocket::isFatal() const
{
  // TCP 套接字不会保持在致命错误状态。
  LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "isFatal() not valid for non-secure connections"));
  return false;
}

uint32_t TCPSocket::getSize() const
{
  Lock lock(&m_mutex);
  return m_inputBuffer.getSize();
}

void TCPSocket::connect(const NetworkAddress &addr)
{
  {
    Lock lock(&m_mutex);

    // 尝试重新连接时返回失败
    if (m_socket == nullptr || m_connected) {
      sendConnectionFailedEvent("busy");
      return;
    }

    try {
      if (ARCH->connectSocket(m_socket, addr.getAddress())) {
        sendEvent(EventTypes::DataSocketConnected);
        onConnected();
      } else {
        // 正在连接
        m_writable = true;
      }
    } catch (const ArchNetworkException &e) {
      throw SocketConnectException(e.what());
    }
  }
  setJob(newJob());
}

void TCPSocket::init()
{
  // 默认状态
  m_connected = false;
  m_readable = false;
  m_writable = false;

  try {
    // 关闭 Nagle 算法（合并小数据包再发送），因为我们会发送大量需要及时送达的短消息。
    // 例如鼠标移动消息如果延迟，作用就小得多。
    ARCH->setNoDelayOnSocket(m_socket, true);

    // 开启保活检测，避免失效连接一直占着资源
    ARCH->setKeepAliveOnSocket(m_socket, true);
  } catch (const ArchNetworkException &e) {
    try {
      ARCH->closeSocket(m_socket);
      m_socket = nullptr;
    } catch (const ArchNetworkException &e) {
      // 忽略错误，这里没有更多办法
      LOG_WARN("error closing socket: %s", e.what());
    }
    throw SocketCreateException(e.what());
  }
}

TCPSocket::JobResult TCPSocket::doRead()
{
  uint8_t buffer[4096];
  // 注意：不需要 memset，因为 readSocket 会填充 buffer
  size_t bytesRead = 0;

  bytesRead = ARCH->readSocket(m_socket, buffer, sizeof(buffer));

  if (bytesRead > 0) {
    bool wasEmpty = (m_inputBuffer.getSize() == 0);

    // 尽可能多地读取，到达高水位时暂停，防止恶意或停滞的对端让缓冲无限增长。
    // 消费方读完缓冲后会重新启用读取，见 read()。
    do {
      m_inputBuffer.write(buffer, static_cast<uint32_t>(bytesRead));

      if (m_inputBuffer.getSize() >= s_inputBufferHighWater) {
        m_readPaused = true;
        break;
      }

      bytesRead = ARCH->readSocket(m_socket, buffer, sizeof(buffer));
    } while (bytesRead > 0);

    // 如果输入缓冲原本为空，发送输入就绪事件
    if (wasEmpty) {
      sendEvent(EventTypes::StreamInputReady);
    }

    if (m_readPaused) {
      return JobResult::New;
    }
  } else {
    // 远端流的写入端已挂断，因此本端输入已关闭；
    // 但缓冲里还有数据要读，不要清空。
    sendEvent(EventTypes::StreamInputShutdown);
    if (!m_writable && m_inputBuffer.getSize() == 0) {
      sendEvent(EventTypes::SocketDisconnected);
      m_connected = false;
    }
    m_readable = false;
    return JobResult::New;
  }

  return JobResult::Retry;
}

TCPSocket::JobResult TCPSocket::doWrite()
{
  // 写入数据
  uint32_t bufferSize = 0;
  int bytesWrote = 0;

  bufferSize = m_outputBuffer.getSize();
  const void *buffer = m_outputBuffer.peek(bufferSize);
  bytesWrote = static_cast<int>(ARCH->writeSocket(m_socket, buffer, bufferSize));

  if (bytesWrote > 0) {
    discardWrittenData(bytesWrote);
    return JobResult::New;
  }

  return JobResult::Retry;
}

void TCPSocket::setJob(ISocketMultiplexerJob *job)
{
  // 多路复用器会删除旧任务
  if (job == nullptr) {
    m_socketMultiplexer->removeSocket(this);
  } else {
    m_socketMultiplexer->addSocket(this, job);
  }
}

ISocketMultiplexerJob *TCPSocket::newJob()
{
  // 注意：进入时必须持有 m_mutex

  if (m_socket == nullptr) {
    return nullptr;
  } else if (!m_connected) {
    assert(!m_readable);
    if (!(m_readable || m_writable)) {
      return nullptr;
    }
    return new TSocketMultiplexerMethodJob<TCPSocket>(
        this, &TCPSocket::serviceConnecting, m_socket, m_readable, m_writable
    );
  } else {
    const bool wantRead = m_readable && !m_readPaused;
    const bool wantWrite = m_writable && (m_outputBuffer.getSize() > 0);
    if (!wantRead && !wantWrite && !m_readPaused) {
      return nullptr;
    }
    // 暂停期间任务仍保持注册（不关注读取），避免套接字被移除；
    // 缓冲排空后 read() 会重新启用读取。
    return new TSocketMultiplexerMethodJob<TCPSocket>(
        this, &TCPSocket::serviceConnected, m_socket, wantRead, wantWrite
    );
  }
}

void TCPSocket::sendConnectionFailedEvent(const char *msg)
{
  auto info = std::make_unique<ConnectionFailedInfo>(msg);
  m_events->addEvent(Event(EventTypes::DataSocketConnectionFailed, getEventTarget(), std::move(info)));
}

void TCPSocket::sendEvent(EventTypes type)
{
  m_events->addEvent(Event(type, getEventTarget()));
}

void TCPSocket::discardWrittenData(int bytesWrote)
{
  m_outputBuffer.pop(bytesWrote);
  if (m_outputBuffer.getSize() == 0) {
    sendEvent(EventTypes::StreamOutputFlushed);
    m_flushed = true;
    m_flushed.broadcast();
  }
}

void TCPSocket::onConnected()
{
  m_connected = true;
  m_readable = true;
  m_writable = true;
}

void TCPSocket::onInputShutdown()
{
  m_inputBuffer.pop(m_inputBuffer.getSize());
  m_readable = false;
}

void TCPSocket::onOutputShutdown()
{
  m_outputBuffer.pop(m_outputBuffer.getSize());
  m_writable = false;

  // 现在已全部写出
  m_flushed = true;
  m_flushed.broadcast();
}

void TCPSocket::onDisconnected()
{
  // 已断开
  onInputShutdown();
  onOutputShutdown();
  m_connected = false;
}

ISocketMultiplexerJob *TCPSocket::serviceConnecting(ISocketMultiplexerJob *job, bool, bool write, bool error)
{
  Lock lock(&m_mutex);

  // 本应只在 error 为 true 时检查错误，但检查新套接字应当是安全的，
  // 而正在连接的套接字也应当是新的。Mac OS X 似乎有个问题：非阻塞流套接字
  // 即使连接立即失败，select 仍可能报告它可写（即已连接）。
  // 在 OS X 10.3.4 上启动 Synergy 客户端并连接到没有运行 Synergy 服务器的系统，
  // 就能轻易复现：客户端声称连接成功后很快断开（猜测是因为 read 返回 0 字节）。
  // 遗憾的是，Synergy 会立即重连并重复此过程，导致 CPU 空转。
  // 好在 OS X 连接失败时会正确设置套接字的 SO_ERROR，因此检查错误有效。
  // （奇怪的是 OS X 有时不会报告连接被拒绝，但至少也不会报告套接字可写，
  // 这样 Synergy 可以等待连接超时。）
  if (error || true) {
    try {
      // 连接可能已经失败或成功
      ARCH->throwErrorOnSocket(m_socket);
    } catch (const ArchNetworkException &e) {
      sendConnectionFailedEvent(e.what());
      onDisconnected();
      return newJob();
    }
  }

  if (write) {
    sendEvent(EventTypes::DataSocketConnected);
    onConnected();
    return newJob();
  }

  return job;
}

ISocketMultiplexerJob *TCPSocket::serviceConnected(ISocketMultiplexerJob *job, bool read, bool write, bool error)
{
  using enum EventTypes;
  using enum JobResult;
  Lock lock(&m_mutex);

  if (error) {
    sendEvent(SocketDisconnected);
    onDisconnected();
    return newJob();
  }

  JobResult readResult = Retry;
  JobResult writeResult = Retry;

  if (write) {
    try {
      writeResult = doWrite();
    } catch (ArchNetworkShutdownException &) {
      // 远端流的读取端已挂断，因此本端输出已关闭。
      onOutputShutdown();
      sendEvent(StreamOutputShutdown);
      if (!m_readable && m_inputBuffer.getSize() == 0) {
        sendEvent(SocketDisconnected);
        m_connected = false;
      }
      writeResult = New;
    } catch (ArchNetworkDisconnectedException &) {
      // 流已挂断
      onDisconnected();
      sendEvent(SocketDisconnected);
      writeResult = New;
    } catch (ArchNetworkException &e) {
      // 其他写入错误
      LOG_WARN("error writing socket: %s", e.what());
      onDisconnected();
      sendEvent(StreamOutputError);
      sendEvent(SocketDisconnected);
      writeResult = New;
    }
  }

  if (read && m_readable) {
    try {
      readResult = doRead();
    } catch (ArchNetworkDisconnectedException &) {
      // 流已挂断
      sendEvent(SocketDisconnected);
      onDisconnected();
      readResult = New;
    } catch (ArchNetworkException &e) {
      // 忽略其他读取错误
      LOG_WARN("error reading socket: %s", e.what());
    }
  }

  if (readResult == Break || writeResult == Break)
    return nullptr;

  if (writeResult == New || readResult == New)
    return newJob();

  return job;
}
