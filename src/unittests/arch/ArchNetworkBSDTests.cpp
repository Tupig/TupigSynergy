/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include <QElapsedTimer>
#include <QTest>

#include "arch/Arch.h"

#include <arpa/inet.h>
#include <array>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <string>
#include <sys/socket.h>
#include <tuple>
#include <vector>

namespace {
constexpr qint64 kWaitDeadlineMilliseconds = 2000;

class LoopbackSockets
{
public:
  ~LoopbackSockets()
  {
    close();
  }

  bool openListener()
  {
    listener = ARCH->newSocket(IArchNetwork::AddressFamily::INet, IArchNetwork::SocketType::Stream);
    const auto addresses = ARCH->nameToAddr("127.0.0.1");
    addresses_.insert(addresses_.end(), addresses.begin(), addresses.end());
    if (addresses_.empty())
      return false;
    loopbackAddress = addresses_.front();
    ARCH->setAddrPort(loopbackAddress, 0);
    ARCH->bindSocket(listener, loopbackAddress);
    ARCH->listenOnSocket(listener);
    return true;
  }

  int boundPort() const
  {
    sockaddr_in bound{};
    auto length = static_cast<socklen_t>(sizeof(bound));
    if (getsockname(listener->m_fd, reinterpret_cast<sockaddr *>(&bound), &length) != 0 || length != sizeof(bound) ||
        bound.sin_family != AF_INET || bound.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
      return 0;
    }
    return ntohs(bound.sin_port);
  }

  void connect(int port)
  {
    remoteAddress = ARCH->copyAddr(loopbackAddress);
    addresses_.push_back(remoteAddress);
    ARCH->setAddrPort(remoteAddress, port);
    client = ARCH->newSocket(IArchNetwork::AddressFamily::INet, IArchNetwork::SocketType::Stream);
    connectCompletedImmediately = ARCH->connectSocket(client, remoteAddress);
  }

  bool waitFor(ArchSocket socket, unsigned short events)
  {
    QElapsedTimer elapsed;
    elapsed.start();
    return waitFor(socket, events, elapsed);
  }

  bool waitFor(ArchSocket socket, unsigned short events, const QElapsedTimer &elapsed)
  {
    while (!elapsed.hasExpired(kWaitDeadlineMilliseconds)) {
      IArchNetwork::PollEntry entry{};
      entry.m_socket = socket;
      entry.m_events = events;
      const auto ready = ARCH->pollSocket(&entry, 1, 0.05);
      if ((entry.m_revents & (IArchNetwork::PollEventMask::Error | IArchNetwork::PollEventMask::Invalid)) != 0)
        return false;
      if (ready > 0 && (entry.m_revents & events) != 0)
        return true;
    }
    return false;
  }

  void accept()
  {
    accepted = ARCH->acceptSocket(listener, &peerAddress);
  }

  void close() noexcept
  {
    closeSocket(accepted);
    closeSocket(client);
    closeSocket(listener);
    if (peerAddress) {
      try {
        ARCH->closeAddr(peerAddress);
      } catch (...) {
      }
    }
    for (const auto address : addresses_) {
      try {
        ARCH->closeAddr(address);
      } catch (...) {
      }
    }
    addresses_.clear();
    peerAddress = nullptr;
    remoteAddress = nullptr;
    loopbackAddress = nullptr;
  }

  ArchSocket listener = nullptr;
  ArchSocket client = nullptr;
  ArchSocket accepted = nullptr;
  ArchNetAddress peerAddress = nullptr;
  ArchNetAddress loopbackAddress = nullptr;
  ArchNetAddress remoteAddress = nullptr;
  bool connectCompletedImmediately = false;

private:
  void closeSocket(ArchSocket &socket) noexcept
  {
    if (!socket)
      return;
    try {
      ARCH->closeSocket(socket);
    } catch (...) {
    }
    socket = nullptr;
  }

  std::vector<ArchNetAddress> addresses_;
};

void writeAll(LoopbackSockets &sockets, ArchSocket socket, const char *data, size_t size)
{
  QElapsedTimer elapsed;
  elapsed.start();
  for (size_t offset = 0; offset < size;) {
    QVERIFY(!elapsed.hasExpired(kWaitDeadlineMilliseconds));
    const auto written = ARCH->writeSocket(socket, data + offset, size - offset);
    if (written == 0) {
      QVERIFY(sockets.waitFor(socket, IArchNetwork::PollEventMask::Out, elapsed));
      continue;
    }
    offset += written;
  }
}

void readAll(LoopbackSockets &sockets, ArchSocket socket, char *data, size_t size)
{
  QElapsedTimer elapsed;
  elapsed.start();
  for (size_t offset = 0; offset < size;) {
    QVERIFY(!elapsed.hasExpired(kWaitDeadlineMilliseconds));
    QVERIFY(sockets.waitFor(socket, IArchNetwork::PollEventMask::In, elapsed));
    const auto read = ARCH->readSocket(socket, data + offset, size - offset);
    QVERIFY(read > 0);
    offset += read;
  }
}
} // namespace

class ArchNetworkBSDTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void ipv4LoopbackConnectAcceptPollRoundTripAndHalfClose()
  {
    LoopbackSockets sockets;
    QVERIFY(sockets.openListener());
    QCOMPARE(ARCH->addrToString(sockets.loopbackAddress), std::string("127.0.0.1"));
    const auto port = sockets.boundPort();
    QVERIFY(port > 0);

    // COV-001 negative control: before a local connect, the nonblocking
    // listener must not manufacture a peer or leave an address allocation.
    ArchNetAddress noPeer = nullptr;
    QCOMPARE(ARCH->acceptSocket(sockets.listener, &noPeer), nullptr);
    QCOMPARE(noPeer, nullptr);

    sockets.connect(port);
    if (!sockets.connectCompletedImmediately)
      QVERIFY(sockets.waitFor(sockets.client, IArchNetwork::PollEventMask::Out));
    ARCH->throwErrorOnSocket(sockets.client);

    QVERIFY(sockets.waitFor(sockets.listener, IArchNetwork::PollEventMask::In));
    sockets.accept();
    QVERIFY(sockets.accepted != nullptr);
    QVERIFY(sockets.peerAddress != nullptr);
    QCOMPARE(ARCH->addrToString(sockets.peerAddress), std::string("127.0.0.1"));
    QVERIFY(ARCH->getAddrPort(sockets.peerAddress) > 0);

    std::ignore = ARCH->setNoDelayOnSocket(sockets.client, true);
    ARCH->setKeepAliveOnSocket(sockets.client, true);
    int option = 0;
    auto optionSize = static_cast<socklen_t>(sizeof(option));
    QCOMPARE(getsockopt(sockets.client->m_fd, IPPROTO_TCP, TCP_NODELAY, &option, &optionSize), 0);
    QVERIFY(option != 0);
    optionSize = static_cast<socklen_t>(sizeof(option));
    QCOMPARE(getsockopt(sockets.client->m_fd, SOL_SOCKET, SO_KEEPALIVE, &option, &optionSize), 0);
    QVERIFY(option != 0);

    constexpr std::array payload{'C', 'O', 'V', '-', '0', '0', '1', '\n'};
    std::array<char, payload.size()> received{};
    writeAll(sockets, sockets.client, payload.data(), payload.size());
    readAll(sockets, sockets.accepted, received.data(), received.size());
    QVERIFY(received == payload);

    ARCH->closeSocketForWrite(sockets.client);
    QVERIFY(sockets.waitFor(sockets.accepted, IArchNetwork::PollEventMask::In));
    char eof = 0;
    // The wrapper returns zero for both EOF and a transient nonblocking read.
    QCOMPARE(recv(sockets.accepted->m_fd, &eof, 1, MSG_PEEK), ssize_t{0});
    QCOMPARE(ARCH->readSocket(sockets.accepted, &eof, 1), size_t{0});
  }
};

static Arch arch;
QTEST_GUILESS_MAIN(ArchNetworkBSDTests)

#include "ArchNetworkBSDTests.moc"
