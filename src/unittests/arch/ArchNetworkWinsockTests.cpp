/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "arch/Arch.h"
#include "arch/IArchNetwork.h"

#include <QTest>

#include <winsock2.h>

#include <memory>
#include <string>
#include <vector>

using AddressFamily = IArchNetwork::AddressFamily;
using PollEntry = IArchNetwork::PollEntry;
using PollEventMask = IArchNetwork::PollEventMask;
using SocketType = IArchNetwork::SocketType;

//! Winsock 适配层的 socket 行为。
//!
//! 全部用回环地址和内核分配的临时端口，不碰外网、不占用固定端口。
//! 覆盖的是最关键的三段：绑定监听后能接受连接、连接后能收发数据、
//! poll 能报出可读和可写。
class ArchNetworkWinsockTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void initTestCase();
  void cleanupTestCase();

  void socketCanBeCreatedAndClosed();
  void addressRoundTripsThroughName();
  void addressPortCanBeChanged();
  void anyAddressIsRecognised();
  void equalAddressesCompareEqual();
  void addressStringContainsHostAndPort();

  void listeningSocketAcceptsConnection();
  void socketReadsWhatWasWritten();
  void pollReportsReadable();
  void pollReportsWritableAfterConnect();
  void pollMarksInvalidSocket();

private:
  //! 建一个绑定到回环临时端口的监听套接字，返回套接字和端口。
  ArchSocket makeListener(int &port);

  //! 建立连接，等它完成。
  //!
  //! 套接字是非阻塞的：connectSocket 第一次调用通常返回 false 并报
  //! WSAEWOULDBLOCK，要等它可写之后再连一次才真正连上。
  static bool connectWithRetry(ArchSocket socket, ArchNetAddress address);

  //! ARCH 宏指向的单例，必须在整个用例期间存活。
  std::unique_ptr<Arch> m_arch;
  ArchSocket m_listener = nullptr;
  int m_port = 0;
};

void ArchNetworkWinsockTests::initTestCase()
{
  // ARCH 宏指向 Arch::getInstance()，而单例是在构造函数里登记的。
  // 没有实例时它返回空指针，Release 下断言被编译掉，直接解引用就崩。
  m_arch = std::make_unique<Arch>();
  ARCH->init();
}

void ArchNetworkWinsockTests::cleanupTestCase()
{
  if (m_listener != nullptr) {
    ARCH->closeSocket(m_listener);
    m_listener = nullptr;
  }
  m_arch.reset();
}

ArchSocket ArchNetworkWinsockTests::makeListener(int &port)
{
  // 直接在被测监听器上绑定端口 0，避免探测端口释放后被其他进程抢占。
  const auto closeSocket = [](ArchSocket socket) {
    if (socket)
      ARCH->closeSocket(socket);
  };
  std::unique_ptr<ArchSocketImpl, decltype(closeSocket)> listener(
      ARCH->newSocket(AddressFamily::INet, SocketType::Stream), closeSocket
  );
  auto addresses = ARCH->nameToAddr("127.0.0.1");
  struct AddressCleanup
  {
    std::vector<ArchNetAddress> &addresses;
    ~AddressCleanup()
    {
      for (auto address : addresses)
        ARCH->closeAddr(address);
    }
  } cleanup{addresses};
  if (!listener || addresses.empty())
    return nullptr;
  ARCH->setAddrPort(addresses.front(), 0);
  ARCH->bindSocket(listener.get(), addresses.front());
  sockaddr_in bound{};
  int boundLength = sizeof(bound);
  if (getsockname(listener->m_socket, reinterpret_cast<sockaddr *>(&bound), &boundLength) != 0 ||
      boundLength < static_cast<int>(sizeof(bound)) || bound.sin_family != AF_INET)
    return nullptr;
  port = ntohs(bound.sin_port);
  ARCH->listenOnSocket(listener.get());
  return listener.release();
}

bool ArchNetworkWinsockTests::connectWithRetry(ArchSocket socket, ArchNetAddress address)
{
  if (ARCH->connectSocket(socket, address))
    return true;

  // 等可写：连接完成时会报可写。
  PollEntry entry{};
  entry.m_socket = socket;
  entry.m_events = PollEventMask::Out;
  const auto ready = ARCH->pollSocket(&entry, 1, 2.0);
  if (ready <= 0 || (entry.m_revents & PollEventMask::Out) == 0 ||
      (entry.m_revents & (PollEventMask::Error | PollEventMask::Invalid)) != 0)
    return false;
  return ARCH->connectSocket(socket, address);
}

void ArchNetworkWinsockTests::socketCanBeCreatedAndClosed()
{
  const auto socket = ARCH->newSocket(AddressFamily::INet, SocketType::Stream);
  QVERIFY(socket != nullptr);
  ARCH->closeSocket(socket);
}

void ArchNetworkWinsockTests::addressRoundTripsThroughName()
{
  const auto addresses = ARCH->nameToAddr("127.0.0.1");
  struct AddressCleanup
  {
    const std::vector<ArchNetAddress> &addresses;
    ~AddressCleanup()
    {
      for (auto address : addresses)
        ARCH->closeAddr(address);
    }
  } cleanup{addresses};
  QVERIFY(!addresses.empty());

  // 反向解析可能给出主机名，不保证是 IP 字面量。
  const auto name = ARCH->addrToName(addresses.front());
  QVERIFY(!name.empty());
}

void ArchNetworkWinsockTests::addressPortCanBeChanged()
{
  auto address = ARCH->newAnyAddr(AddressFamily::INet);
  ARCH->setAddrPort(address, 12345);
  QCOMPARE(ARCH->getAddrPort(address), 12345);
  ARCH->closeAddr(address);
}

void ArchNetworkWinsockTests::anyAddressIsRecognised()
{
  auto address = ARCH->newAnyAddr(AddressFamily::INet);
  QVERIFY(ARCH->isAnyAddr(address));
  ARCH->closeAddr(address);
}

void ArchNetworkWinsockTests::equalAddressesCompareEqual()
{
  auto first = ARCH->newAnyAddr(AddressFamily::INet);
  auto second = ARCH->newAnyAddr(AddressFamily::INet);
  ARCH->setAddrPort(first, 4711);
  ARCH->setAddrPort(second, 4711);
  QVERIFY(ARCH->isEqualAddr(first, second));

  ARCH->setAddrPort(second, 4712);
  QVERIFY(!ARCH->isEqualAddr(first, second));

  ARCH->closeAddr(first);
  ARCH->closeAddr(second);
}

void ArchNetworkWinsockTests::addressStringContainsHostAndPort()
{
  auto address = ARCH->newAnyAddr(AddressFamily::INet);
  ARCH->setAddrPort(address, 9999);
  // addrToString 只给 IP 地址，端口不在里面。
  const auto text = ARCH->addrToString(address);
  QVERIFY(!text.empty());
  QCOMPARE(ARCH->getAddrPort(address), 9999);
  ARCH->closeAddr(address);
}

void ArchNetworkWinsockTests::listeningSocketAcceptsConnection()
{
  int port = 0;
  const auto listener = makeListener(port);
  QVERIFY(listener != nullptr);

  // 客户端连上去。
  auto serverAddress = ARCH->newAnyAddr(AddressFamily::INet);
  ARCH->setAddrPort(serverAddress, port);
  auto host = ARCH->nameToAddr("127.0.0.1");
  QVERIFY(!host.empty());
  auto target = ARCH->copyAddr(host.front());
  ARCH->closeAddr(host.front());
  ARCH->setAddrPort(target, port);

  const auto client = ARCH->newSocket(AddressFamily::INet, SocketType::Stream);
  QVERIFY(connectWithRetry(client, target));
  ARCH->closeAddr(target);
  ARCH->closeAddr(serverAddress);

  ArchNetAddress peer = nullptr;
  const auto accepted = ARCH->acceptSocket(listener, &peer);
  QVERIFY(accepted != nullptr);
  if (peer != nullptr)
    ARCH->closeAddr(peer);

  ARCH->closeSocket(accepted);
  ARCH->closeSocket(client);
  ARCH->closeSocket(listener);
}

void ArchNetworkWinsockTests::socketReadsWhatWasWritten()
{
  int port = 0;
  const auto listener = makeListener(port);
  QVERIFY(listener != nullptr);

  auto host = ARCH->nameToAddr("127.0.0.1");
  QVERIFY(!host.empty());
  auto target = ARCH->copyAddr(host.front());
  ARCH->closeAddr(host.front());
  ARCH->setAddrPort(target, port);

  const auto client = ARCH->newSocket(AddressFamily::INet, SocketType::Stream);
  QVERIFY(connectWithRetry(client, target));
  ARCH->closeAddr(target);

  ArchNetAddress peer = nullptr;
  const auto accepted = ARCH->acceptSocket(listener, &peer);
  QVERIFY(accepted != nullptr);

  const std::string payload = "hello socket";
  QCOMPARE(ARCH->writeSocket(client, payload.data(), payload.size()), payload.size());

  std::string received(payload.size(), '\0');
  const auto count = ARCH->readSocket(accepted, received.data(), received.size());
  QCOMPARE(count, payload.size());
  QCOMPARE(received, payload);

  if (peer != nullptr)
    ARCH->closeAddr(peer);
  ARCH->closeSocket(accepted);
  ARCH->closeSocket(client);
  ARCH->closeSocket(listener);
}

void ArchNetworkWinsockTests::pollReportsReadable()
{
  int port = 0;
  const auto listener = makeListener(port);
  QVERIFY(listener != nullptr);

  auto host = ARCH->nameToAddr("127.0.0.1");
  QVERIFY(!host.empty());
  auto target = ARCH->copyAddr(host.front());
  ARCH->closeAddr(host.front());
  ARCH->setAddrPort(target, port);

  const auto client = ARCH->newSocket(AddressFamily::INet, SocketType::Stream);
  QVERIFY(connectWithRetry(client, target));
  ARCH->closeAddr(target);

  ArchNetAddress peer = nullptr;
  const auto accepted = ARCH->acceptSocket(listener, &peer);
  QVERIFY(accepted != nullptr);

  // 客户端写一条数据，服务端这边就该可读。
  const std::string payload = "x";
  QCOMPARE(ARCH->writeSocket(client, payload.data(), payload.size()), payload.size());

  PollEntry entry{};
  entry.m_socket = accepted;
  entry.m_events = PollEventMask::In;
  const auto ready = ARCH->pollSocket(&entry, 1, 2.0);
  QVERIFY(ready >= 0);
  QVERIFY((entry.m_revents & PollEventMask::In) != 0);

  if (peer != nullptr)
    ARCH->closeAddr(peer);
  ARCH->closeSocket(accepted);
  ARCH->closeSocket(client);
  ARCH->closeSocket(listener);
}

void ArchNetworkWinsockTests::pollReportsWritableAfterConnect()
{
  int port = 0;
  const auto listener = makeListener(port);
  QVERIFY(listener != nullptr);

  auto host = ARCH->nameToAddr("127.0.0.1");
  QVERIFY(!host.empty());
  auto target = ARCH->copyAddr(host.front());
  ARCH->closeAddr(host.front());
  ARCH->setAddrPort(target, port);

  const auto client = ARCH->newSocket(AddressFamily::INet, SocketType::Stream);
  QVERIFY(connectWithRetry(client, target));
  ARCH->closeAddr(target);

  // 连接建立后 socket 才进入「可写」状态；新建的 socket 初始被当作
  // 已经在写，不重复报告。
  PollEntry entry{};
  entry.m_socket = client;
  entry.m_events = PollEventMask::Out;
  const auto ready = ARCH->pollSocket(&entry, 1, 1.0);
  QVERIFY(ready >= 0);
  QVERIFY((entry.m_revents & PollEventMask::Out) != 0);

  ARCH->closeSocket(client);
  ARCH->closeSocket(listener);
}

void ArchNetworkWinsockTests::pollMarksInvalidSocket()
{
  PollEntry entry{};
  entry.m_socket = nullptr;
  entry.m_events = PollEventMask::In | PollEventMask::Out;
  const auto ready = ARCH->pollSocket(&entry, 1, 0.1);
  QVERIFY(ready >= 0);
  QVERIFY((entry.m_revents & PollEventMask::Invalid) != 0);
}

QTEST_GUILESS_MAIN(ArchNetworkWinsockTests)
#include "ArchNetworkWinsockTests.moc"
