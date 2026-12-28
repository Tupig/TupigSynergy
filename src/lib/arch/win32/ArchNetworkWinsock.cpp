/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "arch/win32/ArchNetworkWinsock.h"
#include "arch/Arch.h"
#include "arch/ArchException.h"
#include "arch/IArchMultithread.h"
#include "arch/win32/ArchMultithreadWindows.h"
#include "arch/win32/XArchWindows.h"
#include "base/Log.h"

#include <memory>

static const int s_family[] = {
    PF_UNSPEC,
    PF_INET,
    PF_INET6,
};
static const int s_type[] = {SOCK_DGRAM, SOCK_STREAM};

static SOCKET(PASCAL FAR *accept_winsock)(SOCKET s, struct sockaddr FAR *addr, int FAR *addrlen);
static int(PASCAL FAR *bind_winsock)(SOCKET s, const struct sockaddr FAR *addr, int namelen);
static int(PASCAL FAR *close_winsock)(SOCKET s);
static int(PASCAL FAR *connect_winsock)(SOCKET s, const struct sockaddr FAR *name, int namelen);
static int(PASCAL FAR *gethostname_winsock)(char FAR *name, int namelen);
static int(PASCAL FAR *getsockerror_winsock)(void);
static int(PASCAL FAR *getsockopt_winsock)(SOCKET s, int level, int optname, void FAR *optval, int FAR *optlen);
static u_short(PASCAL FAR *htons_winsock)(u_short v);
static char FAR *(PASCAL FAR *inet_ntoa_winsock)(struct in_addr in);
static unsigned long(PASCAL FAR *inet_addr_winsock)(const char FAR *cp);
static int(PASCAL FAR *ioctl_winsock)(SOCKET s, int cmd, void FAR *data);
static int(PASCAL FAR *listen_winsock)(SOCKET s, int backlog);
static u_short(PASCAL FAR *ntohs_winsock)(u_short v);
static int(PASCAL FAR *recv_winsock)(SOCKET s, void FAR *buf, int len, int flags);
static int(PASCAL FAR *select_winsock)(
    int nfds, fd_set FAR *readfds, fd_set FAR *writefds, fd_set FAR *exceptfds, const struct timeval FAR *timeout
);
static int(PASCAL FAR *send_winsock)(SOCKET s, const void FAR *buf, int len, int flags);
static int(PASCAL FAR *setsockopt_winsock)(SOCKET s, int level, int optname, const void FAR *optval, int optlen);
static int(PASCAL FAR *shutdown_winsock)(SOCKET s, int how);
static SOCKET(PASCAL FAR *socket_winsock)(int af, int type, int protocol);
static struct hostent FAR *(PASCAL FAR *gethostbyaddr_winsock)(const char FAR *addr, int len, int type);
static struct hostent FAR *(PASCAL FAR *gethostbyname_winsock)(const char FAR *name);
static int(PASCAL FAR *WSACleanup_winsock)(void);
static int(PASCAL FAR *WSAFDIsSet_winsock)(SOCKET, fd_set FAR *fdset);
static WSAEVENT(PASCAL FAR *WSACreateEvent_winsock)(void);
static BOOL(PASCAL FAR *WSACloseEvent_winsock)(WSAEVENT);
static BOOL(PASCAL FAR *WSASetEvent_winsock)(WSAEVENT);
static BOOL(PASCAL FAR *WSAResetEvent_winsock)(WSAEVENT);
static int(PASCAL FAR *WSAEventSelect_winsock)(SOCKET, WSAEVENT, long);
static DWORD(PASCAL FAR *WSAWaitForMultipleEvents_winsock)(DWORD, const WSAEVENT FAR *, BOOL, DWORD, BOOL);
static int(PASCAL FAR *WSAEnumNetworkEvents_winsock)(SOCKET, WSAEVENT, LPWSANETWORKEVENTS);

#undef FD_ISSET
#define FD_ISSET(fd, set) WSAFDIsSet_winsock((SOCKET)(fd), (fd_set FAR *)(set))

#define setfunc(var, name, type) var = (type)netGetProcAddress(module, #name)

static HMODULE s_networkModule = nullptr;

static FARPROC netGetProcAddress(HMODULE module, LPCSTR name)
{
  FARPROC func = ::GetProcAddress(module, name);
  if (!func) {
    throw ArchNetworkSupportException("");
  }
  return func;
}

ArchNetAddressImpl *ArchNetAddressImpl::alloc(size_t size)
{
  auto *addr = new ArchNetAddressImpl{};
  addr->m_len = static_cast<int>(size);
  return addr;
}

//
// ArchNetworkWinsock
//

ArchNetworkWinsock::~ArchNetworkWinsock()
{
  for (const auto event : m_unblockEvents) {
    if (event != nullptr && *event != WSA_INVALID_EVENT && WSACloseEvent_winsock != nullptr) {
      WSACloseEvent_winsock(*event);
    }
    delete event;
  }
  m_unblockEvents.clear();
  if (s_networkModule != nullptr) {
    WSACleanup_winsock();
    ::FreeLibrary(s_networkModule);

    WSACleanup_winsock = nullptr;
    s_networkModule = nullptr;
  }
}

void ArchNetworkWinsock::init()
{
  static const wchar_t *s_library[] = {L"ws2_32.dll"};

  assert(WSACleanup_winsock == nullptr);
  assert(s_networkModule == nullptr);

  // 挨个试 winsock 库
  for (size_t i = 0; i < sizeof(s_library) / sizeof(s_library[0]); ++i) {
    try {
      initModule((HMODULE)::LoadLibrary(s_library[i]));
      return;
    } catch (ArchNetworkException &) {
      // 不管
    }
  }

  // 一个库都初始化不了
  throw ArchNetworkSupportException("Cannot load winsock library");
}

void ArchNetworkWinsock::initModule(HMODULE module)
{
  if (module == nullptr) {
    throw ArchNetworkSupportException("");
  }

  // 取启动函数地址
  int(PASCAL FAR * startup)(WORD, LPWSADATA);
  setfunc(startup, WSAStartup, int(PASCAL FAR *)(WORD, LPWSADATA));

  // 启动网络库
  WORD version = MAKEWORD(2 /*major*/, 2 /*minor*/);
  WSADATA data;
  int err = startup(version, &data);
  if (data.wVersion != version) {
    throw ArchNetworkSupportException(windowsErrorToString(err));
  }
  if (err != 0) {
    // 其它初始化错误
    throwError(err);
  }

  // 取各函数地址
  setfunc(accept_winsock, accept, SOCKET(PASCAL FAR *)(SOCKET s, struct sockaddr FAR * addr, int FAR *addrlen));
  setfunc(bind_winsock, bind, int(PASCAL FAR *)(SOCKET s, const struct sockaddr FAR *addr, int namelen));
  setfunc(close_winsock, closesocket, int(PASCAL FAR *)(SOCKET s));
  setfunc(connect_winsock, connect, int(PASCAL FAR *)(SOCKET s, const struct sockaddr FAR *name, int namelen));
  setfunc(gethostname_winsock, gethostname, int(PASCAL FAR *)(char FAR *name, int namelen));
  setfunc(getsockerror_winsock, WSAGetLastError, int(PASCAL FAR *)(void));
  setfunc(
      getsockopt_winsock, getsockopt,
      int(PASCAL FAR *)(SOCKET s, int level, int optname, void FAR *optval, int FAR *optlen)
  );
  setfunc(htons_winsock, htons, u_short(PASCAL FAR *)(u_short v));
  setfunc(inet_ntoa_winsock, inet_ntoa, char FAR *(PASCAL FAR *)(struct in_addr in));
  setfunc(inet_addr_winsock, inet_addr, unsigned long(PASCAL FAR *)(const char FAR *cp));
  setfunc(ioctl_winsock, ioctlsocket, int(PASCAL FAR *)(SOCKET s, int cmd, void FAR *));
  setfunc(listen_winsock, listen, int(PASCAL FAR *)(SOCKET s, int backlog));
  setfunc(ntohs_winsock, ntohs, u_short(PASCAL FAR *)(u_short v));
  setfunc(recv_winsock, recv, int(PASCAL FAR *)(SOCKET s, void FAR *buf, int len, int flags));
  setfunc(
      select_winsock, select,
      int(PASCAL FAR *)(
          int nfds, fd_set FAR *readfds, fd_set FAR *writefds, fd_set FAR *exceptfds, const struct timeval FAR *timeout
      )
  );
  setfunc(send_winsock, send, int(PASCAL FAR *)(SOCKET s, const void FAR *buf, int len, int flags));
  setfunc(
      setsockopt_winsock, setsockopt,
      int(PASCAL FAR *)(SOCKET s, int level, int optname, const void FAR *optval, int optlen)
  );
  setfunc(shutdown_winsock, shutdown, int(PASCAL FAR *)(SOCKET s, int how));
  setfunc(socket_winsock, socket, SOCKET(PASCAL FAR *)(int af, int type, int protocol));
  setfunc(
      gethostbyaddr_winsock, gethostbyaddr, struct hostent FAR * (PASCAL FAR *)(const char FAR *addr, int len, int type)
  );
  setfunc(gethostbyname_winsock, gethostbyname, struct hostent FAR * (PASCAL FAR *)(const char FAR *name));
  setfunc(WSACleanup_winsock, WSACleanup, int(PASCAL FAR *)(void));
  setfunc(WSAFDIsSet_winsock, __WSAFDIsSet, int(PASCAL FAR *)(SOCKET, fd_set FAR *));
  setfunc(WSACreateEvent_winsock, WSACreateEvent, WSAEVENT(PASCAL FAR *)(void));
  setfunc(WSACloseEvent_winsock, WSACloseEvent, BOOL(PASCAL FAR *)(WSAEVENT));
  setfunc(WSASetEvent_winsock, WSASetEvent, BOOL(PASCAL FAR *)(WSAEVENT));
  setfunc(WSAResetEvent_winsock, WSAResetEvent, BOOL(PASCAL FAR *)(WSAEVENT));
  setfunc(WSAEventSelect_winsock, WSAEventSelect, int(PASCAL FAR *)(SOCKET, WSAEVENT, long));
  setfunc(
      WSAWaitForMultipleEvents_winsock, WSAWaitForMultipleEvents,
      DWORD(PASCAL FAR *)(DWORD, const WSAEVENT FAR *, BOOL, DWORD, BOOL)
  );
  setfunc(WSAEnumNetworkEvents_winsock, WSAEnumNetworkEvents, int(PASCAL FAR *)(SOCKET, WSAEVENT, LPWSANETWORKEVENTS));

  s_networkModule = module;
}

ArchSocket ArchNetworkWinsock::newSocket(AddressFamily family, SocketType type)
{
  // 建套接字
  SOCKET fd = socket_winsock(s_family[static_cast<int>(family)], s_type[static_cast<int>(type)], 0);
  if (fd == INVALID_SOCKET) {
    throwError(getsockerror_winsock());
  }
  try {
    setBlockingOnSocket(fd, false);
    BOOL flag = 0;
    int size = sizeof(flag);
    if (setsockopt_winsock(fd, IPPROTO_IPV6, IPV6_V6ONLY, &flag, size) == SOCKET_ERROR) {
      throwError(getsockerror_winsock());
    }
  } catch (...) {
    close_winsock(fd);
    throw;
  }

  // 分配套接字对象
  ArchSocketImpl *socket = new ArchSocketImpl;
  socket->m_socket = fd;
  socket->m_refCount = 1;
  socket->m_event = WSACreateEvent_winsock();
  socket->m_pollWrite = true;
  return socket;
}

ArchSocket ArchNetworkWinsock::copySocket(ArchSocket s)
{
  assert(s != nullptr);

  // 加引用并返回
  std::scoped_lock lock{m_mutex};
  ++s->m_refCount;
  return s;
}

void ArchNetworkWinsock::closeSocket(ArchSocket s)
{
  assert(s != nullptr);

  // 减引用，记录是否该释放
  bool doClose = false;
  {
    std::scoped_lock lock{m_mutex};
    doClose = (--s->m_refCount == 0);
  }

  // 需要就关掉套接字
  if (doClose) {
    if (close_winsock(s->m_socket) == SOCKET_ERROR) {
      // 关闭失败。把引用加回去再抛。
      int err = getsockerror_winsock();
      {
        std::scoped_lock lock{m_mutex};
        ++s->m_refCount;
      }
      throwError(err);
    }
    WSACloseEvent_winsock(s->m_event);
    delete s;
  }
}

void ArchNetworkWinsock::closeSocketForRead(ArchSocket s)
{
  assert(s != nullptr);

  if (shutdown_winsock(s->m_socket, SD_RECEIVE) == SOCKET_ERROR) {
    if (getsockerror_winsock() != WSAENOTCONN) {
      throwError(getsockerror_winsock());
    }
  }
}

void ArchNetworkWinsock::closeSocketForWrite(ArchSocket s)
{
  assert(s != nullptr);

  if (shutdown_winsock(s->m_socket, SD_SEND) == SOCKET_ERROR) {
    if (getsockerror_winsock() != WSAENOTCONN) {
      throwError(getsockerror_winsock());
    }
  }
}

void ArchNetworkWinsock::bindSocket(ArchSocket s, ArchNetAddress addr)
{
  assert(s != nullptr);
  assert(addr != nullptr);

  if (bind_winsock(s->m_socket, TYPED_ADDR(struct sockaddr, addr), addr->m_len) != ERROR_SUCCESS) {
    throwError(getsockerror_winsock());
  }
}

void ArchNetworkWinsock::listenOnSocket(ArchSocket s)
{
  assert(s != nullptr);

  // 积压队列长度写死（backlog：等待 accept 的连接数上限）
  if (listen_winsock(s->m_socket, 3) != ERROR_SUCCESS) {
    throwError(getsockerror_winsock());
  }
}

ArchSocket ArchNetworkWinsock::acceptSocket(ArchSocket s, ArchNetAddress *const addr)
{
  assert(s != nullptr);

  // 建新套接字和临时地址
  std::unique_ptr<ArchNetAddressImpl> tmp(ArchNetAddressImpl::alloc(sizeof(struct sockaddr_in6)));
  auto socket = std::make_unique<ArchSocketImpl>();

  // 在套接字上 accept（接受连接）
  SOCKET fd = accept_winsock(s->m_socket, TYPED_ADDR(struct sockaddr, tmp), &tmp->m_len);
  if (fd == INVALID_SOCKET) {
    int err = getsockerror_winsock();
    if (addr) {
      *addr = nullptr;
    }
    if (err == WSAEWOULDBLOCK) {
      return nullptr;
    }
    throwError(err);
  }

  try {
    setBlockingOnSocket(fd, false);
  } catch (...) {
    close_winsock(fd);
    if (addr) {
      *addr = nullptr;
    }
    throw;
  }

  // 初始化套接字对象
  socket->m_socket = fd;
  socket->m_refCount = 1;
  socket->m_event = WSACreateEvent_winsock();
  socket->m_pollWrite = true;

  // 要的话把对端地址交出去
  if (addr != nullptr) {
    *addr = tmp.release();
  }

  return socket.release();
}

bool ArchNetworkWinsock::connectSocket(ArchSocket s, ArchNetAddress addr)
{
  assert(s != nullptr);
  assert(addr != nullptr);

  if (connect_winsock(s->m_socket, TYPED_ADDR(struct sockaddr, addr), addr->m_len) == SOCKET_ERROR) {
    if (getsockerror_winsock() == WSAEISCONN) {
      return true;
    }
    if (getsockerror_winsock() == WSAEWOULDBLOCK) {
      return false;
    }
    throwError(getsockerror_winsock());
  }
  return true;
}

int ArchNetworkWinsock::pollSocket(PollEntry pe[], int num, double timeout)
{
  int i;
  DWORD n;

  // 准备好套接字和等待列表
  bool canRead = false;
  bool canWrite = false;
  WSAEVENT *events = (WSAEVENT *)alloca((num + 1) * sizeof(WSAEVENT));
  for (i = 0, n = 0; i < num; ++i) {
    // 重置返回标志
    pe[i].m_revents = 0;

    // 套接字是坏的就标无效，看下一个
    if (pe[i].m_socket == nullptr) {
      pe[i].m_revents |= PollEventMask::Invalid;
      continue;
    }

    // 挑出要监听的事件
    long socketEvents = 0;
    if ((pe[i].m_events & PollEventMask::In) != 0) {
      socketEvents |= FD_READ | FD_ACCEPT | FD_CLOSE;
    }
    if ((pe[i].m_events & PollEventMask::Out) != 0) {
      socketEvents |= FD_WRITE | FD_CONNECT | FD_CLOSE;

      // m_pollWrite 为 false 就当套接字可写。winsock 只在
      // 从不可写变成可写时才发通知，平时不报。
      if (!pe[i].m_socket->m_pollWrite) {
        canWrite = true;
        pe[i].m_revents |= PollEventMask::Out;
      }
    }

    // 没监听任何事件就跳过这个套接字
    if (socketEvents == 0) {
      continue;
    }

    // 让套接字登记这些事件
    WSAEventSelect_winsock(pe[i].m_socket->m_socket, pe[i].m_socket->m_event, socketEvents);

    // 事件记录可能被某个换了任务的快照消费掉。
    // 这里查一下当前可读性，但不消费未取的数据和连接。
    if ((pe[i].m_events & PollEventMask::In) != 0) {
      fd_set readSet;
      FD_ZERO(&readSet);
      FD_SET(pe[i].m_socket->m_socket, &readSet);
      timeval immediate{0, 0};
      const int readable = select_winsock(0, &readSet, nullptr, nullptr, &immediate);
      if (readable == SOCKET_ERROR) {
        const int error = getsockerror_winsock();
        throwError(error);
      }
      if (readable > 0) {
        canRead = true;
        pe[i].m_revents |= PollEventMask::In;
      }
    }

    // 把套接字事件加进等待列表
    events[n++] = pe[i].m_socket->m_event;
  }

  // 没有套接字就立刻返回
  if (n == 0) {
    return 0;
  }

  // 加上解锁事件
  ArchMultithreadWindows *mt = ArchMultithreadWindows::getInstance();
  ArchThread thread = mt->newCurrentThread();
  WSAEVENT *unblockEvent = (WSAEVENT *)mt->getNetworkDataForThread(thread);
  ARCH->closeThread(thread);
  if (unblockEvent == nullptr) {
    unblockEvent = new WSAEVENT;
    m_unblockEvents.push_back(unblockEvent);
    *unblockEvent = WSACreateEvent_winsock();
    mt->setNetworkDataForCurrentThread(unblockEvent);
  }
  events[n++] = *unblockEvent;

  // 准备超时
  DWORD t = (timeout < 0.0) ? INFINITE : (DWORD)(1000.0 * timeout);
  if (canRead || canWrite) {
    // 已经确定能读或能写就不要阻塞
    t = 0;
  }

  // 等待
  DWORD result = WSAWaitForMultipleEvents_winsock(n, events, FALSE, t, FALSE);

  // 重置解锁事件
  WSAResetEvent_winsock(*unblockEvent);

  // 处理结果
  if (result == WSA_WAIT_FAILED) {
    if (getsockerror_winsock() == WSAEINTR) {
      // 系统调用被打断
      ARCH->testCancelThread();
      return 0;
    }
    throwError(getsockerror_winsock());
  }
  if (result == WSA_WAIT_TIMEOUT && !canRead && !canWrite) {
    return 0;
  }
  if (result == WSA_WAIT_EVENT_0 + n - 1) {
    // 解锁事件被触发
    return 0;
  }
  for (i = 0, n = 0; i < num; ++i) {
    // 跳过没查的事件
    if (pe[i].m_socket == nullptr || (pe[i].m_events & (PollEventMask::In | PollEventMask::Out)) == 0) {
      continue;
    }

    // 取事件
    WSANETWORKEVENTS info;
    if (WSAEnumNetworkEvents_winsock(pe[i].m_socket->m_socket, pe[i].m_socket->m_event, &info) == SOCKET_ERROR) {
      continue;
    }
    if ((info.lNetworkEvents & FD_READ) != 0) {
      pe[i].m_revents |= PollEventMask::In;
    }
    if ((info.lNetworkEvents & FD_ACCEPT) != 0) {
      pe[i].m_revents |= PollEventMask::In;
    }
    if ((info.lNetworkEvents & FD_WRITE) != 0) {
      pe[i].m_revents |= PollEventMask::Out;

      // 套接字现在可写了，poll（轮询）可写就别白费劲了，
      // 等它变成不可写再说。
      pe[i].m_socket->m_pollWrite = false;
    }
    if ((info.lNetworkEvents & FD_CONNECT) != 0) {
      if (info.iErrorCode[FD_CONNECT_BIT] != 0) {
        pe[i].m_revents |= PollEventMask::Error;
      } else {
        pe[i].m_revents |= PollEventMask::Out;
        pe[i].m_socket->m_pollWrite = false;
      }
    }
    if ((info.lNetworkEvents & FD_CLOSE) != 0) {
      if (info.iErrorCode[FD_CLOSE_BIT] != 0) {
        pe[i].m_revents |= PollEventMask::Error;
      } else {
        if ((pe[i].m_events & PollEventMask::In) != 0) {
          pe[i].m_revents |= PollEventMask::In;
        }
        if ((pe[i].m_events & PollEventMask::Out) != 0) {
          pe[i].m_revents |= PollEventMask::Out;
        }
      }
    }
    if (pe[i].m_revents != 0) {
      ++n;
    }
  }

  return (int)n;
}

void ArchNetworkWinsock::unblockPollSocket(ArchThread thread)
{
  // 触发解锁事件
  ArchMultithreadWindows *mt = ArchMultithreadWindows::getInstance();
  WSAEVENT *unblockEvent = (WSAEVENT *)mt->getNetworkDataForThread(thread);
  if (unblockEvent != nullptr) {
    WSASetEvent_winsock(*unblockEvent);
  }
}

size_t ArchNetworkWinsock::readSocket(ArchSocket s, void *buf, size_t len)
{
  assert(s != nullptr);

  int n = recv_winsock(s->m_socket, buf, (int)len, 0);
  if (n == SOCKET_ERROR) {
    int err = getsockerror_winsock();
    if (err == WSAEINTR || err == WSAEWOULDBLOCK) {
      return 0;
    }
    throwError(err);
  }
  return static_cast<size_t>(n);
}

size_t ArchNetworkWinsock::writeSocket(ArchSocket s, const void *buf, size_t len)
{
  assert(s != nullptr);

  int n = send_winsock(s->m_socket, buf, (int)len, 0);
  if (n == SOCKET_ERROR) {
    int err = getsockerror_winsock();
    if (err == WSAEINTR) {
      return 0;
    }
    if (err == WSAEWOULDBLOCK) {
      s->m_pollWrite = true;
      return 0;
    }
    throwError(err);
  }
  return static_cast<size_t>(n);
}

void ArchNetworkWinsock::throwErrorOnSocket(ArchSocket s)
{
  assert(s != nullptr);

  // 从套接字那层拿错误
  int err = 0;
  int size = sizeof(err);
  if (getsockopt_winsock(s->m_socket, SOL_SOCKET, SO_ERROR, &err, &size) == SOCKET_ERROR) {
    err = getsockerror_winsock();
  }

  // 有错就抛
  if (err != 0) {
    throwError(err);
  }
}

void ArchNetworkWinsock::setBlockingOnSocket(SOCKET s, bool blocking)
{
  assert(s != 0);

  int flag = blocking ? 0 : 1;
  if (ioctl_winsock(s, FIONBIO, &flag) == SOCKET_ERROR) {
    throwError(getsockerror_winsock());
  }
}

bool ArchNetworkWinsock::setNoDelayOnSocket(ArchSocket s, bool noDelay)
{
  assert(s != nullptr);

  // 取旧状态
  BOOL oflag = FALSE;
  int size = sizeof(oflag);
  if (getsockopt_winsock(s->m_socket, IPPROTO_TCP, TCP_NODELAY, &oflag, &size) == SOCKET_ERROR) {
    throwError(getsockerror_winsock());
  }

  // 设新状态
  BOOL flag = noDelay ? 1 : 0;
  size = sizeof(flag);
  if (setsockopt_winsock(s->m_socket, IPPROTO_TCP, TCP_NODELAY, &flag, size) == SOCKET_ERROR) {
    throwError(getsockerror_winsock());
  }

  return (oflag != 0);
}

void ArchNetworkWinsock::setKeepAliveOnSocket(ArchSocket s, bool keepAlive)
{
  if (!s) {
    throwError(WSAEINVAL);
  }
  int opt = keepAlive;
  if (setsockopt_winsock(s->m_socket, SOL_SOCKET, SO_KEEPALIVE, &opt, sizeof(opt)) == SOCKET_ERROR) {
    throwError(getsockerror_winsock());
  }
}

bool ArchNetworkWinsock::setReuseAddrOnSocket(ArchSocket, bool)
{
  LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "socket re-use not supported on windows"));
  return false;
}

ArchNetAddress ArchNetworkWinsock::newAnyAddr(AddressFamily family)
{
  ArchNetAddressImpl *addr = nullptr;
  switch (family) {
  case AddressFamily::INet: {
    addr = ArchNetAddressImpl::alloc(sizeof(struct sockaddr_in));
    struct sockaddr_in *ipAddr = TYPED_ADDR(struct sockaddr_in, addr);
    ipAddr->sin_family = AF_INET;
    ipAddr->sin_port = 0;
    ipAddr->sin_addr.s_addr = INADDR_ANY;
    break;
  }

  case AddressFamily::INet6: {
    addr = ArchNetAddressImpl::alloc(sizeof(struct sockaddr_in6));
    struct sockaddr_in6 *ipAddr = TYPED_ADDR(struct sockaddr_in6, addr);
    ipAddr->sin6_family = AF_INET6;
    ipAddr->sin6_port = 0;
    memcpy(&ipAddr->sin6_addr, &in6addr_any, sizeof(in6addr_any));
    break;
  }

  default:
    throw ArchNetworkException("invalid family");
  }
  return addr;
}

ArchNetAddress ArchNetworkWinsock::copyAddr(ArchNetAddress addr)
{
  assert(addr != nullptr);

  ArchNetAddressImpl *copy = ArchNetAddressImpl::alloc(addr->m_len);
  memcpy(TYPED_ADDR(void, copy), TYPED_ADDR(void, addr), addr->m_len);
  return copy;
}

std::vector<ArchNetAddress> ArchNetworkWinsock::nameToAddr(const std::string &name)
{
  struct addrinfo hints{};
  struct addrinfo *pResult = nullptr;
  hints.ai_family = AF_UNSPEC;

  std::scoped_lock lock{m_mutex};
  if (const int ret = getaddrinfo(name.c_str(), nullptr, &hints, &pResult); ret != 0) {
    throwNameError(ret);
  }
  const std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> result(pResult, freeaddrinfo);

  std::vector<std::unique_ptr<ArchNetAddressImpl>> resolved;
  for (const auto *address = result.get(); address != nullptr; address = address->ai_next) {
    size_t size = 0;
    if (address->ai_family == AF_INET) {
      size = sizeof(struct sockaddr_in);
    } else if (address->ai_family == AF_INET6) {
      size = sizeof(struct sockaddr_in6);
    }
    if (size == 0 || address->ai_addr == nullptr || address->ai_addrlen != size)
      continue;

    std::unique_ptr<ArchNetAddressImpl> copy(ArchNetAddressImpl::alloc(size));
    memcpy(&copy->m_addr, address->ai_addr, size);
    resolved.push_back(std::move(copy));
  }

  std::vector<ArchNetAddress> addresses;
  addresses.reserve(resolved.size());
  for (auto &address : resolved)
    addresses.push_back(address.release());
  return addresses;
}

void ArchNetworkWinsock::closeAddr(ArchNetAddress addr)
{
  assert(addr != nullptr);

  delete addr;
}

std::string ArchNetworkWinsock::addrToName(ArchNetAddress addr)
{
  assert(addr != nullptr);

  char host[1024];
  char service[20];
  int ret =
      getnameinfo(TYPED_ADDR(struct sockaddr, addr), addr->m_len, host, sizeof(host), service, sizeof(service), 0);

  if (ret != 0) {
    throwNameError(ret);
  }

  // return (primary) name
  std::string name = host;
  return name;
}

std::string ArchNetworkWinsock::addrToString(ArchNetAddress addr)
{
  assert(addr != nullptr);

  switch (getAddrFamily(addr)) {
  case AddressFamily::INet: {
    struct sockaddr_in *ipAddr = TYPED_ADDR(struct sockaddr_in, addr);
    return inet_ntoa_winsock(ipAddr->sin_addr);
  }

  case AddressFamily::INet6: {
    char strAddr[INET6_ADDRSTRLEN];
    struct sockaddr_in6 *ipAddr = TYPED_ADDR(struct sockaddr_in6, addr);
    inet_ntop(AF_INET6, &ipAddr->sin6_addr, strAddr, INET6_ADDRSTRLEN);
    return strAddr;
  }

  default:
    throw ArchNetworkException("unknown address family");
  }
}

IArchNetwork::AddressFamily ArchNetworkWinsock::getAddrFamily(ArchNetAddress addr)
{
  assert(addr != nullptr);

  switch (addr->m_addr.ss_family) {
  case AF_INET:
    return AddressFamily::INet;

  case AF_INET6:
    return AddressFamily::INet6;

  default:
    return AddressFamily::Unknown;
  }
}

void ArchNetworkWinsock::setAddrPort(ArchNetAddress addr, int port)
{
  assert(addr != nullptr);

  switch (getAddrFamily(addr)) {
  case AddressFamily::INet: {
    struct sockaddr_in *ipAddr = TYPED_ADDR(struct sockaddr_in, addr);
    ipAddr->sin_port = htons_winsock(static_cast<u_short>(port));
    break;
  }

  case AddressFamily::INet6: {
    struct sockaddr_in6 *ipAddr = TYPED_ADDR(struct sockaddr_in6, addr);
    ipAddr->sin6_port = htons_winsock(static_cast<u_short>(port));
    break;
  }

  default:
    throw ArchNetworkException("unknown address family");
  }
}

int ArchNetworkWinsock::getAddrPort(ArchNetAddress addr)
{
  assert(addr != nullptr);

  switch (getAddrFamily(addr)) {
  case AddressFamily::INet: {
    struct sockaddr_in *ipAddr = TYPED_ADDR(struct sockaddr_in, addr);
    return ntohs_winsock(ipAddr->sin_port);
  }

  case AddressFamily::INet6: {
    struct sockaddr_in6 *ipAddr = TYPED_ADDR(struct sockaddr_in6, addr);
    return ntohs_winsock(ipAddr->sin6_port);
  }

  default:
    throw ArchNetworkException("unknown address family");
  }
}

bool ArchNetworkWinsock::isAnyAddr(ArchNetAddress addr)
{
  assert(addr != nullptr);

  switch (getAddrFamily(addr)) {
  case AddressFamily::INet: {
    struct sockaddr_in *ipAddr = TYPED_ADDR(struct sockaddr_in, addr);
    return (addr->m_len == sizeof(struct sockaddr_in) && ipAddr->sin_addr.s_addr == INADDR_ANY);
  }

  case AddressFamily::INet6: {
    struct sockaddr_in6 *ipAddr = TYPED_ADDR(struct sockaddr_in6, addr);
    return (
        addr->m_len == sizeof(struct sockaddr_in6) && memcmp(&ipAddr->sin6_addr, &in6addr_any, sizeof(in6addr_any)) == 0
    );
  }

  default:
    throw ArchNetworkException("unknown address family");
  }
}

bool ArchNetworkWinsock::isEqualAddr(ArchNetAddress a, ArchNetAddress b)
{
  return (a == b || (a->m_len == b->m_len && memcmp(&a->m_addr, &b->m_addr, a->m_len) == 0));
}

[[noreturn]] void ArchNetworkWinsock::throwError(int err) const
{
  switch (err) {
  case WSAEACCES:
    throw ArchNetworkAccessException(windowsErrorToString(err));

  case WSAEMFILE:
  case WSAENOBUFS:
  case WSAENETDOWN:
    throw ArchNetworkResourceException(windowsErrorToString(err));

  case WSAEPROTOTYPE:
  case WSAEPROTONOSUPPORT:
  case WSAEAFNOSUPPORT:
  case WSAEPFNOSUPPORT:
  case WSAESOCKTNOSUPPORT:
  case WSAEINVAL:
  case WSAENOPROTOOPT:
  case WSAEOPNOTSUPP:
  case WSAESHUTDOWN:
  case WSANOTINITIALISED:
  case WSAVERNOTSUPPORTED:
  case WSASYSNOTREADY:
    throw ArchNetworkSupportException(windowsErrorToString(err));

  case WSAEADDRNOTAVAIL:
    throw ArchNetworkNoAddressException(windowsErrorToString(err));

  case WSAEADDRINUSE:
    throw ArchNetworkAddressInUseException(windowsErrorToString(err));

  case WSAEHOSTUNREACH:
  case WSAENETUNREACH:
    throw ArchNetworkNoRouteException(windowsErrorToString(err));

  case WSAENOTCONN:
    throw ArchNetworkNotConnectedException(windowsErrorToString(err));

  case WSAEDISCON:
    throw ArchNetworkShutdownException(windowsErrorToString(err));

  case WSAENETRESET:
  case WSAECONNABORTED:
  case WSAECONNRESET:
    throw ArchNetworkDisconnectedException(windowsErrorToString(err));

  case WSAECONNREFUSED:
    throw ArchNetworkConnectionRefusedException(windowsErrorToString(err));

  case WSAEHOSTDOWN:
  case WSAETIMEDOUT:
    throw ArchNetworkTimedOutException(windowsErrorToString(err));

  case WSAHOST_NOT_FOUND:
    throw ArchNetworkNameUnknownException(windowsErrorToString(err));

  case WSANO_DATA:
    throw ArchNetworkNameNoAddressException(windowsErrorToString(err));

  case WSANO_RECOVERY:
    throw ArchNetworkNameFailureException(windowsErrorToString(err));

  case WSATRY_AGAIN:
    throw ArchNetworkNameUnavailableException(windowsErrorToString(err));

  default:
    throw ArchNetworkException(windowsErrorToString(err));
  }
}

[[noreturn]] void ArchNetworkWinsock::throwNameError(int err) const
{
  switch (err) {
  case WSAHOST_NOT_FOUND:
    throw ArchNetworkNameUnknownException(windowsErrorToString(err));

  case WSANO_DATA:
    throw ArchNetworkNameNoAddressException(windowsErrorToString(err));

  case WSANO_RECOVERY:
    throw ArchNetworkNameFailureException(windowsErrorToString(err));

  case WSATRY_AGAIN:
    throw ArchNetworkNameUnavailableException(windowsErrorToString(err));

  default:
    throw ArchNetworkNameException(windowsErrorToString(err));
  }
}
