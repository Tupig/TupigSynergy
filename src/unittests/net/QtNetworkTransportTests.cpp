/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */
#include "QtNetworkTransportTests.h"
#include "net/NetworkAddress.h"
#include "net/QtNetworkTransport.h"
#include "net/SocketException.h"
#include <QCoreApplication>
#include <QEventLoop>
#include <QHostAddress>
#include <QSignalSpy>
#include <QSslError>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <functional>
#include <memory>

namespace {
bool waitFor(const std::function<bool()> &done)
{
  if (done())
    return true;
  QEventLoop loop;
  QTimer timeout;
  timeout.setSingleShot(true);
  QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
  QTimer condition;
  QObject::connect(&condition, &QTimer::timeout, &loop, [&] {
    if (done())
      loop.quit();
  });
  timeout.start(5000);
  condition.start(1);
  loop.exec();
  return done();
}

//! A socket that accepts only two bytes per write so the transport's queue
//! accounting can be observed without depending on OS socket-buffer timing.
class PartialWriteSocket : public QTcpSocket
{
public:
  void markConnected()
  {
    setSocketState(QAbstractSocket::ConnectedState);
    setOpenMode(QIODevice::ReadWrite);
  }

  QByteArray acceptedBytes() const
  {
    return m_accepted;
  }

  QByteArray wireBytes() const
  {
    return m_wire;
  }

  void finishAccepted()
  {
    const auto bytes = m_accepted.size();
    m_accepted.clear();
    if (bytes > 0)
      Q_EMIT bytesWritten(bytes);
  }

protected:
  qint64 writeData(const char *data, qint64 size) override
  {
    const auto accepted = (std::min)(size, qint64{2});
    if (accepted > 0) {
      m_accepted.append(data, static_cast<int>(accepted));
      m_wire.append(data, static_cast<int>(accepted));
    }
    return accepted;
  }

private:
  QByteArray m_accepted;
  QByteArray m_wire;
};

std::unique_ptr<QTcpSocket> connectPeer(QtNetworkTransport &transport, QTcpServer &server)
{
  transport.connect(NetworkAddress("127.0.0.1", server.serverPort()));
  if (!waitFor([&] { return transport.isConnected() && server.hasPendingConnections(); }))
    return {};
  return std::unique_ptr<QTcpSocket>(server.nextPendingConnection());
}

bool sendBytes(QTcpSocket &peer, QtNetworkTransport &transport, const QByteArray &bytes)
{
  if (peer.write(bytes) != bytes.size())
    return false;
  peer.flush();
  return waitFor([&] { return transport.getSize() == static_cast<uint32_t>(bytes.size()); });
}
} // namespace

void QtNetworkTransportTests::initTestCase()
{
  m_log.setFilter(LogLevel::Level::Error);
#ifdef Q_OS_WIN
  m_arch.init();
#endif
}

void QtNetworkTransportTests::reconnectPreservesOnlyNewBytes_data()
{
  QTest::addColumn<int>("consumed");
  QTest::addColumn<bool>("doubleClose");
  QTest::newRow("unread") << 0 << false;
  QTest::newRow("partial") << 3 << false;
  QTest::newRow("fully-read") << 10 << false;
  QTest::newRow("partial-double-close") << 3 << true;
}

void QtNetworkTransportTests::reconnectPreservesOnlyNewBytes()
{
  QFETCH(int, consumed);
  QFETCH(bool, doubleClose);
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  QtNetworkTransport transport;
  auto peer = connectPeer(transport, server);
  QVERIFY(peer);
  QVERIFY(sendBytes(*peer, transport, QByteArray("OLD-012345", 10)));
  char discarded[10];
  QCOMPARE(transport.read(discarded, consumed), static_cast<uint32_t>(consumed));
  transport.close();
  if (doubleClose)
    transport.close();
  QVERIFY(waitFor([&] { return peer->state() == QAbstractSocket::UnconnectedState; }));
  QCOMPARE(transport.getSize(), 0u);
  peer.reset();
  peer = connectPeer(transport, server);
  QVERIFY(peer);
  QCOMPARE(peer->write("NEW-xyz", 7), qint64{7});
  peer->flush();
  QVERIFY(waitFor([&] { return transport.isReady(); }));
  char result[10] = {};
  QCOMPARE(transport.read(result, sizeof(result)), 7u);
  QCOMPARE(QByteArray(result, 7), QByteArray("NEW-xyz", 7));
  QCOMPARE(transport.getSize(), 0u);
}

void QtNetworkTransportTests::repeatedReconnect()
{
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  QtNetworkTransport transport;
  for (unsigned cycle = 0; cycle < 100; ++cycle) {
    auto old = connectPeer(transport, server);
    QVERIFY(old);
    QByteArray previous("OLD-012345", 10);
    previous[9] = static_cast<char>(cycle);
    QVERIFY(sendBytes(*old, transport, previous));
    char bytes[10];
    QCOMPARE(transport.read(bytes, 3), 3u);
    transport.close();
    QVERIFY(waitFor([&] { return old->state() == QAbstractSocket::UnconnectedState; }));
    old.reset();
    auto fresh = connectPeer(transport, server);
    QVERIFY(fresh);
    QByteArray next("NEW-xyz", 7);
    next[6] = static_cast<char>(cycle);
    QCOMPARE(fresh->write(next), qint64{7});
    fresh->flush();
    QVERIFY(waitFor([&] { return transport.isReady(); }));
    QCOMPARE(transport.read(bytes, sizeof(bytes)), 7u);
    QCOMPARE(QByteArray(bytes, 7), next);
    transport.close();
    QVERIFY(waitFor([&] { return fresh->state() == QAbstractSocket::UnconnectedState; }));
  }
}

void QtNetworkTransportTests::failedConnectionCanRetry()
{
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  const auto port = server.serverPort();
  server.close();
  QtNetworkTransport transport;
  QSignalSpy errors(&transport, &QtNetworkTransport::transportError);
  transport.connect(NetworkAddress("127.0.0.1", port));
  QVERIFY(waitFor([&] { return !errors.empty(); }));
  QVERIFY(!transport.isConnected());
  transport.close();
  QVERIFY(server.listen(QHostAddress::LocalHost, port));
  auto peer = connectPeer(transport, server);
  QVERIFY(peer);
  QVERIFY(!transport.isFatal());
  QVERIFY(sendBytes(*peer, transport, QByteArray("retry", 5)));
  char result[5];
  QCOMPARE(transport.read(result, sizeof(result)), 5u);
  QCOMPARE(QByteArray(result, 5), QByteArray("retry", 5));
}

void QtNetworkTransportTests::nullableReadDiscards()
{
  // Run this selected slot in an isolated test process for the baseline crash probe.
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  QtNetworkTransport transport;
  auto peer = connectPeer(transport, server);
  QVERIFY(peer);
  QCOMPARE(transport.read(nullptr, 10), 0u);
  QVERIFY(sendBytes(*peer, transport, QByteArray("0123456789", 10)));
  QCOMPARE(transport.read(nullptr, 0), 0u);
  QCOMPARE(transport.getSize(), 10u);
  QCOMPARE(transport.read(nullptr, 3), 3u);
  QCOMPARE(transport.getSize(), 7u);
  char result[10];
  QCOMPARE(transport.read(result, sizeof(result)), 7u);
  QCOMPARE(QByteArray(result, 7), QByteArray("3456789", 7));
  QVERIFY(sendBytes(*peer, transport, QByteArray("abcdefghij", 10)));
  QCOMPARE(transport.read(result, 2), 2u);
  QCOMPARE(transport.read(nullptr, 3), 3u);
  QCOMPARE(transport.read(result, sizeof(result)), 5u);
  QCOMPARE(QByteArray(result, 5), QByteArray("fghij", 5));
  QVERIFY(sendBytes(*peer, transport, QByteArray("klmnopqrst", 10)));
  QCOMPARE(transport.read(nullptr, 100), 10u);
  QCOMPARE(transport.read(nullptr, 1), 0u);
  QVERIFY(sendBytes(*peer, transport, QByteArray("uvwxyzABCD", 10)));
  QCOMPARE(transport.read(nullptr, 3), 3u);
  transport.close();
  QVERIFY(waitFor([&] { return peer->state() == QAbstractSocket::UnconnectedState; }));
  peer.reset();
  peer = connectPeer(transport, server);
  QVERIFY(peer);
  QCOMPARE(peer->write("fresh!!", 7), qint64{7});
  peer->flush();
  QVERIFY(waitFor([&] { return transport.isReady(); }));
  QCOMPARE(transport.read(result, sizeof(result)), 7u);
  QCOMPARE(QByteArray(result, 7), QByteArray("fresh!!", 7));
}

void QtNetworkTransportTests::closedTlsSocketIgnoresReadyRead()
{
  QtNetworkTransport transport(SecurityLevel::EncryptedTestOnly);
  auto *socket = qobject_cast<QSslSocket *>(transport.getTcpSocket());
  QVERIFY(socket);
  QVERIFY(!socket->isOpen());
  QSignalSpy received(&transport, &QtNetworkTransport::transportDataReady);

#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
  QTest::failOnWarning();
#endif
  // A pending readyRead callback can run after another callback closes the device.
  QVERIFY(QMetaObject::invokeMethod(socket, "readyRead", Qt::DirectConnection));
  QCOMPARE(received.count(), 0);
  QCOMPARE(transport.getSize(), 0u);
}

void QtNetworkTransportTests::bindRejectsInvalidAndInUseAddresses()
{
  QtNetworkTransport transport;
  QVERIFY_THROWS_EXCEPTION(SocketBindException, transport.bind(NetworkAddress()));

  QTcpServer occupied;
  QVERIFY(occupied.listen(QHostAddress::LocalHost, 0));
  NetworkAddress address(std::string("127.0.0.1"), occupied.serverPort());
  address.resolve();
  QVERIFY_THROWS_EXCEPTION(SocketAddressInUseException, transport.bind(address));
}

void QtNetworkTransportTests::acceptedPlainSocketIsImmediatelyConnected()
{
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  QtNetworkTransport client;
  client.connect(NetworkAddress(std::string("127.0.0.1"), server.serverPort()));
  QVERIFY(waitFor([&] { return client.isConnected() && server.hasPendingConnections(); }));

  auto *acceptedSocket = server.nextPendingConnection();
  QVERIFY(acceptedSocket != nullptr);
  QtNetworkTransport accepted(acceptedSocket);
  QVERIFY(accepted.isConnected());
  accepted.write("accepted", 8);
  QVERIFY(waitFor([&] { return client.getSize() == 8u; }));
  char bytes[8] = {};
  QCOMPARE(client.read(bytes, sizeof(bytes)), 8u);
  QCOMPARE(QByteArray(bytes, sizeof(bytes)), QByteArray("accepted"));
  accepted.close();
  client.close();
  QVERIFY(waitFor([&] { return acceptedSocket->state() == QAbstractSocket::UnconnectedState; }));
}

void QtNetworkTransportTests::tlsConnectRejectsMissingCertificate()
{
  TlsConfig missing;
  QtNetworkTransport noCertificate(SecurityLevel::EncryptedTestOnly, missing);
  noCertificate.connect(NetworkAddress(std::string("127.0.0.1"), 1));
  QVERIFY(noCertificate.isFatal());
  QVERIFY(!noCertificate.isConnected());

  TlsConfig invalid;
  invalid.certificatePath = "/definitely/missing/tupig-identity.pem";
  QtNetworkTransport badCertificate(SecurityLevel::EncryptedTestOnly, invalid);
  badCertificate.connect(NetworkAddress(std::string("127.0.0.1"), 1));
  QVERIFY(badCertificate.isFatal());
  QVERIFY(!badCertificate.isConnected());
}

void QtNetworkTransportTests::errorClassificationAndSslErrors()
{
  QtNetworkTransport transport;
  QSignalSpy errors(&transport, &QtNetworkTransport::transportError);
  transport.onErrorOccurred(QAbstractSocket::ConnectionRefusedError);
  QCOMPARE(errors.count(), 1);
  QVERIFY(!transport.isFatal());

  transport.onErrorOccurred(QAbstractSocket::HostNotFoundError);
  QCOMPARE(errors.count(), 2);
  QVERIFY(transport.isFatal());

  QtNetworkTransport tls(SecurityLevel::EncryptedTestOnly);
  auto *ssl = qobject_cast<QSslSocket *>(tls.getTcpSocket());
  QVERIFY(ssl != nullptr);
  tls.onSslErrors({QSslError(QSslError::SelfSignedCertificate)});
  QVERIFY(!tls.isFatal());
}

void QtNetworkTransportTests::writeQueueOverflowIsFatal()
{
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  QtNetworkTransport transport;
  auto peer = connectPeer(transport, server);
  QVERIFY(peer);
  transport.setWriteQueueLimit(0);
  transport.write("x", 1);
  QVERIFY(transport.isFatal());
  QCOMPARE(transport.getWriteQueueSize(), size_t{0});
}

void QtNetworkTransportTests::partialWriteKeepsUnsentBytes()
{
  auto *socket = new PartialWriteSocket;
  socket->markConnected();
  QtNetworkTransport transport(socket);

  transport.write("ABCD", 4);
  QCOMPARE(socket->acceptedBytes(), QByteArray("AB"));
  QCOMPARE(transport.getWriteQueueSize(), size_t{4});

  socket->finishAccepted();
  QCOMPARE(socket->acceptedBytes(), QByteArray("CD"));
  QCOMPARE(transport.getWriteQueueSize(), size_t{2});

  socket->finishAccepted();
  QCOMPARE(socket->wireBytes(), QByteArray("ABCD"));
  QCOMPARE(transport.getWriteQueueSize(), size_t{0});
}

void QtNetworkTransportTests::readQueueBackpressurePausesAndRecovers()
{
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  QtNetworkTransport transport;
  transport.setReadQueueLimit(8);
  QCOMPARE(transport.getReadQueueLimit(), size_t{8});
  auto peer = connectPeer(transport, server);
  QVERIFY(peer);

  const QByteArray payload(16, 'x');
  QCOMPARE(peer->write(payload), qint64{payload.size()});
  peer->flush();

  QTest::qWait(50);
  QVERIFY(transport.isReadPaused());
  QCOMPARE(transport.getSize(), size_t{8});

  QByteArray received;
  while (received.size() < payload.size()) {
    if (transport.getSize() == 0)
      QVERIFY(waitFor([&] { return transport.getSize() > 0; }));
    char buffer[8];
    const auto count = transport.read(buffer, sizeof(buffer));
    QVERIFY(count > 0);
    received.append(buffer, static_cast<int>(count));
  }
  QCOMPARE(received, payload);
  QCOMPARE(transport.getSize(), size_t{0});
}

void QtNetworkTransportTests::plainListenSocketLifecycle()
{
  QtTransportListenSocket listener(SecurityLevel::PlainText);
  NetworkAddress address(std::string("127.0.0.1"));
  address.resolve();
  QVERIFY(listener.bindAndListen(address));
  QVERIFY(listener.serverPort() > 0);
  QVERIFY(listener.getServerSocketDescriptor() >= 0);
  QCOMPARE(listener.getSocket(), nullptr);

  QtNetworkTransport client;
  client.connect(NetworkAddress(std::string("127.0.0.1"), listener.serverPort()));
  QVERIFY(waitFor([&] { return client.isConnected() && listener.getServer()->hasPendingConnections(); }));
  auto accepted = listener.accept();
  QVERIFY(accepted != nullptr);
  QVERIFY(accepted->isConnected());
  accepted->close();
  client.close();
}

void QtNetworkTransportTests::tlsListenSocketRejectsBadCertificate()
{
  NetworkAddress address(std::string("127.0.0.1"));
  address.resolve();

  QtTransportListenSocket missing(SecurityLevel::EncryptedTestOnly);
  QVERIFY(!missing.bindAndListen(address));
  QCOMPARE(missing.serverPort(), quint16{0});

  TlsConfig invalid;
  invalid.certificatePath = "/definitely/missing/tupig-identity.pem";
  QtTransportListenSocket badCertificate(SecurityLevel::EncryptedTestOnly, invalid);
  QVERIFY(!badCertificate.bindAndListen(address));
  QCOMPARE(badCertificate.serverPort(), quint16{0});
}

QTEST_GUILESS_MAIN(QtNetworkTransportTests)
