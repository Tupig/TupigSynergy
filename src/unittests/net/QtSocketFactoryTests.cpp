/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "QtSocketFactoryTests.h"

#include "arch/Arch.h"
#include "base/Event.h"
#include "base/EventQueue.h"
#include "base/EventTypes.h"
#include "net/FingerprintDatabase.h"
#include "net/IDataSocket.h"
#include "net/IListenSocket.h"
#include "net/NetworkAddress.h"
#include "net/QtNetworkTransport.h"
#include "net/QtSocketFactory.h"
#include "net/SecureUtils.h"
#include "net/SocketException.h"
#include "net/TlsConfig.h"
#include "synergy/ipc/CoreIpcServer.h"

#if defined(Q_OS_WIN)
#include "platform/win32/MSWindowsEventQueueBuffer.h"
#endif

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSslCertificate>
#include <QTimer>

// End-to-end coverage for the Qt network adapters: real loopback sockets,
// the IEventQueue event contract, TLS and fingerprint trust. Certificate and
// trust paths are injected from a private temporary directory, without reading
// Settings or creating a portable-mode marker.

namespace {

TlsConfig testTlsConfig(const QString &certPath)
{
  TlsConfig tls;
  tls.certificatePath = certPath.toStdString();
  tls.trustedClientsDbPath = (QFileInfo(certPath).absolutePath() + "/trusted-clients").toStdString();
  tls.trustedServersDbPath = (QFileInfo(certPath).absolutePath() + "/trusted-servers").toStdString();
  return tls;
}

} // namespace

QtSocketFactoryTests::~QtSocketFactoryTests()
{
  delete m_events;
}

void QtSocketFactoryTests::initTestCase()
{
  m_log.setFilter(LogLevel::Level::Verbose);

  // The event queue reaches for the ARCH singleton (signal handlers), which
  // only the application normally installs.
  static Arch arch;
#if defined(Q_OS_WIN)
  arch.init();
#endif
  static synergy::core::ipc::CoreIpcServer ipc(nullptr);

  QVERIFY(m_directory.isValid());
  m_testDir = m_directory.path();
  m_certPath = m_testDir + "/test-cert.pem";
  synergy::generatePemSelfSignedCert(m_certPath, kMinimumRsaBits);
  QVERIFY(QFile::exists(m_certPath));
}

void QtSocketFactoryTests::cleanupTestCase()
{
  if (m_hadLegacyNetwork)
    qputenv("USE_LEGACY_NETWORK", m_legacyNetwork);
  else
    qunsetenv("USE_LEGACY_NETWORK");
}

void QtSocketFactoryTests::init()
{
  qunsetenv("USE_LEGACY_NETWORK");
  delete m_events;
  m_events = new EventQueue();
#if defined(Q_OS_WIN)
  m_events->adoptBuffer(new MSWindowsEventQueueBuffer(m_events));
  m_events->addHandler(EventTypes::System, m_events->getSystemTarget(), [](const auto &event) {
    const auto *message = static_cast<const MSG *>(event.getData());
    ::TranslateMessage(message);
    ::DispatchMessageW(message);
  });
#endif
}

void QtSocketFactoryTests::cleanup()
{
  qunsetenv("USE_LEGACY_NETWORK");
  delete m_events;
  m_events = nullptr;
}

bool QtSocketFactoryTests::pump(const std::function<bool()> &done, int timeoutMs)
{
  QElapsedTimer timer;
  timer.start();

  // loop() runs the queue on this thread and pumps Qt inside its wait (so
  // QSslSocket/QTcpSocket signals fire between dispatched events). A checker
  // timer posts Quit once the predicate holds or the budget is spent.
  bool quitPosted = false;
  QTimer checker;
  const auto connection = QObject::connect(&checker, &QTimer::timeout, [&] {
    if (!quitPosted && (done() || timer.elapsed() >= timeoutMs)) {
      // Exactly one Quit: posting more would leave a stale Quit in the queue
      // that ends the next pump() immediately.
      quitPosted = true;
      m_events->addEvent(Event(synergy::EventTypes::Quit));
    }
  });
  checker.start(10);

  m_events->loop();

  QObject::disconnect(connection);
  return done();
}

void QtSocketFactoryTests::legacyNetworkFlagHonorsEnv()
{
  QVERIFY(!shouldUseLegacyNetwork());

  qputenv("USE_LEGACY_NETWORK", "1");
  QVERIFY(shouldUseLegacyNetwork());

  qputenv("USE_LEGACY_NETWORK", "0");
  QVERIFY(!shouldUseLegacyNetwork());
}

#if defined(Q_OS_WIN)
void QtSocketFactoryTests::windowsQueueRetainsEventsDuringQtDispatch()
{
  // This case reads native event IDs itself, so it owns the sole Windows buffer.
  m_events->adoptBuffer(nullptr);
  MSWindowsEventQueueBuffer queue(m_events);
  QVERIFY(queue.addEvent(19));
  QVERIFY(queue.addEvent(23));

  QCoreApplication::processEvents();

  const auto eventMessage = ::RegisterWindowMessageW(L"SYNERGY_USER_EVENT");
  QVERIFY(eventMessage != 0);
  MSG pending{};
  QVERIFY(!::PeekMessageW(&pending, nullptr, eventMessage, eventMessage, PM_NOREMOVE));

  for (const uint32_t expected : {19u, 23u}) {
    Event event;
    uint32_t id = 0;
    QCOMPARE(queue.getEvent(event, id), IEventQueueBuffer::Type::User);
    QCOMPARE(id, expected);
  }
}
#endif

void QtSocketFactoryTests::clientBindUsesTheSelectedLocalAddress()
{
  NetworkAddress local("127.0.0.1", 0);
  local.resolve();
  for (const auto security : {SecurityLevel::PlainText, SecurityLevel::PeerAuth}) {
    QtNetworkTransport transport(security, testTlsConfig(m_certPath));
    transport.bind(local);
    QCOMPARE(transport.getTcpSocket()->localAddress(), QHostAddress(QHostAddress::LocalHost));
    QVERIFY(transport.getTcpSocket()->localPort() != 0);
  }

  QTcpServer occupied;
  QVERIFY(occupied.listen(QHostAddress::LocalHost, 0));
  NetworkAddress taken("127.0.0.1", occupied.serverPort());
  taken.resolve();
  QtSocketFactory factory(m_events, testTlsConfig(m_certPath));
  const auto client = factory.create(IArchNetwork::AddressFamily::INet, SecurityLevel::PlainText);
  try {
    client->bind(taken);
    QFAIL("binding an occupied port should fail");
  } catch (const SocketAddressInUseException &) {
  } catch (const SocketBindException &) {
    // Windows can report access denied for an exclusive local endpoint.
  }
}

void QtSocketFactoryTests::plaintextRoundTrip()
{
  QtSocketFactory factory(m_events, testTlsConfig(m_certPath));

  auto listener = factory.createListen(IArchNetwork::AddressFamily::INet, SecurityLevel::PlainText);
  auto *qtListener = dynamic_cast<QtListenSocket *>(listener.get());
  QVERIFY(qtListener != nullptr);

  std::unique_ptr<IDataSocket> serverSocket;
  m_events->addHandler(synergy::EventTypes::ListenSocketConnecting, listener->getEventTarget(), [&](const auto &) {
    if (!serverSocket) {
      serverSocket = listener->accept();
    }
  });

  listener->bind(NetworkAddress("127.0.0.1", 0));
  const quint16 port = qtListener->serverPort();
  QVERIFY(port != 0);

  auto client = factory.create(IArchNetwork::AddressFamily::INet, SecurityLevel::PlainText);
  bool connected = false;
  m_events->addHandler(synergy::EventTypes::DataSocketConnected, client->getEventTarget(), [&](const auto &) {
    connected = true;
  });
  client->connect(NetworkAddress("127.0.0.1", port));

  QVERIFY(pump([&] { return connected && serverSocket != nullptr; }));

  // client -> server
  std::string received;
  m_events->addHandler(synergy::EventTypes::StreamInputReady, serverSocket->getEventTarget(), [&](const auto &) {
    char buffer[64];
    const auto n = serverSocket->read(buffer, sizeof(buffer));
    received.append(buffer, n);
  });
  const char request[] = "hello synergy";
  client->write(request, 13);
  QVERIFY(pump([&] { return received.size() == 13; }));
  QCOMPARE(received, std::string("hello synergy"));

  // server -> client
  std::string response;
  m_events->addHandler(synergy::EventTypes::StreamInputReady, client->getEventTarget(), [&](const auto &) {
    char buffer[64];
    const auto n = client->read(buffer, sizeof(buffer));
    response.append(buffer, n);
  });
  serverSocket->write("pong", 4);
  QVERIFY(pump([&] { return response.size() == 4; }));
  QCOMPARE(response, std::string("pong"));
}

void QtSocketFactoryTests::refusedConnectionReportsOnce_data()
{
  QTest::addColumn<bool>("tls");
  QTest::newRow("plaintext") << false;
  QTest::newRow("tls") << true;
}

void QtSocketFactoryTests::refusedConnectionReportsOnce()
{
  QFETCH(bool, tls);

  QtSocketFactory factory(m_events, testTlsConfig(m_certPath));
  const auto security = tls ? SecurityLevel::PeerAuth : SecurityLevel::PlainText;
  auto client = factory.create(IArchNetwork::AddressFamily::INet, security);
  auto *qtClient = dynamic_cast<QtDataSocket *>(client.get());
  QVERIFY(qtClient != nullptr);
  auto &transport = *qtClient->m_transport;
  const auto target = client->getEventTarget();
  int failures = 0;
  int streamEvents = 0;
  QString failureReason;
  m_events->addHandler(EventTypes::DataSocketConnectionFailed, target, [&](const auto &e) {
    ++failures;
    const auto *info = static_cast<const IDataSocket::ConnectionFailedInfo *>(e.getData());
    if (info != nullptr) {
      failureReason = QString::fromStdString(info->m_what);
    }
  });
  m_events->addHandler(EventTypes::Unknown, target, [&](const auto &) { ++streamEvents; });

  // Inject the transport result because a closed port may time out instead
  // of refusing the connection on some hosts.
  const auto refusal = QStringLiteral("Connection refused by test endpoint");
  Q_EMIT transport.transportError(refusal, false);
  Q_EMIT transport.transportError(QStringLiteral("Later connection error"), false);
  Q_EMIT transport.transportDisconnected();
  client->close();
  m_events->addEvent(Event(EventTypes::Quit));
  m_events->loop();

  QCOMPARE(failures, 1);
  QCOMPARE(failureReason, refusal);
  QCOMPARE(streamEvents, 0);
  QVERIFY(!client->isFatal());
}

void QtSocketFactoryTests::tlsRejectsUntrustedServer()
{
  QtSocketFactory factory(m_events, testTlsConfig(m_certPath));

  auto listener = factory.createListen(IArchNetwork::AddressFamily::INet, SecurityLevel::EncryptedTestOnly);
  auto *qtListener = dynamic_cast<QtListenSocket *>(listener.get());
  QVERIFY(qtListener != nullptr);

  // No trusted-servers database: the client must reject the server.
  QFile::remove(m_testDir + "/trusted-servers");

  std::unique_ptr<IDataSocket> serverSocket;
  bool serverAccepted = false;
  m_events->addHandler(synergy::EventTypes::ListenSocketConnecting, listener->getEventTarget(), [&](const auto &) {
    if (!serverSocket) {
      serverSocket = listener->accept();
      if (serverSocket) {
        m_events->addHandler(
            synergy::EventTypes::ClientListenerAccepted, serverSocket->getEventTarget(),
            [&](const auto &) { serverAccepted = true; }
        );
      }
    }
  });

  listener->bind(NetworkAddress("127.0.0.1", 0));
  const quint16 port = qtListener->serverPort();
  QVERIFY(port != 0);

  auto client = factory.create(IArchNetwork::AddressFamily::INet, SecurityLevel::EncryptedTestOnly);
  bool clientConnected = false;
  bool connectFailed = false;
  QString failureReason;
  m_events->addHandler(synergy::EventTypes::DataSocketSecureConnected, client->getEventTarget(), [&](const auto &) {
    clientConnected = true;
  });
  m_events->addHandler(synergy::EventTypes::DataSocketConnectionFailed, client->getEventTarget(), [&](const auto &e) {
    connectFailed = true;
    if (const auto *info = static_cast<IDataSocket::ConnectionFailedInfo *>(e.getData()); info != nullptr) {
      failureReason = QString::fromStdString(info->m_what);
    }
  });

  client->connect(NetworkAddress("127.0.0.1", port));

  QVERIFY(pump([&] { return connectFailed || clientConnected; }, 20000));
  QVERIFY(connectFailed);
  QVERIFY(!clientConnected);
  // the failure must come from the fingerprint gate, not from any other
  // connection error (port, handshake, etc.)
  QVERIFY2(failureReason.contains(QStringLiteral("fingerprint")), qPrintable(failureReason));
  // (serverAccepted is not asserted here: when the client aborts right after
  // the handshake, QSslServer may never surface the connection at all.)
}

void QtSocketFactoryTests::tlsRejectsWrongFingerprint()
{
  QtSocketFactory factory(m_events, testTlsConfig(m_certPath));

  // Trust a fingerprint that does not belong to the server certificate.
  FingerprintDatabase db;
  QByteArray bogus(32, '\0');
  bogus[0] = '\x01';
  db.addTrusted({QCryptographicHash::Sha256, bogus});
  const QString dbPath = m_testDir + "/trusted-servers";
  QDir().mkpath(QFileInfo(dbPath).absolutePath());
  QVERIFY(db.write(dbPath));

  auto listener = factory.createListen(IArchNetwork::AddressFamily::INet, SecurityLevel::EncryptedTestOnly);
  auto *qtListener = dynamic_cast<QtListenSocket *>(listener.get());
  QVERIFY(qtListener != nullptr);

  std::unique_ptr<IDataSocket> serverSocket;
  m_events->addHandler(synergy::EventTypes::ListenSocketConnecting, listener->getEventTarget(), [&](const auto &) {
    if (!serverSocket) {
      serverSocket = listener->accept();
    }
  });

  listener->bind(NetworkAddress("127.0.0.1", 0));
  const quint16 port = qtListener->serverPort();
  QVERIFY(port != 0);

  auto client = factory.create(IArchNetwork::AddressFamily::INet, SecurityLevel::EncryptedTestOnly);
  bool clientConnected = false;
  bool connectFailed = false;
  QString failureReason;
  m_events->addHandler(synergy::EventTypes::DataSocketSecureConnected, client->getEventTarget(), [&](const auto &) {
    clientConnected = true;
  });
  m_events->addHandler(synergy::EventTypes::DataSocketConnectionFailed, client->getEventTarget(), [&](const auto &e) {
    connectFailed = true;
    if (const auto *info = static_cast<IDataSocket::ConnectionFailedInfo *>(e.getData()); info != nullptr) {
      failureReason = QString::fromStdString(info->m_what);
    }
  });

  client->connect(NetworkAddress("127.0.0.1", port));

  QVERIFY(pump([&] { return connectFailed || clientConnected; }, 20000));
  QVERIFY(connectFailed);
  QVERIFY(!clientConnected);
  QVERIFY2(failureReason.contains(QStringLiteral("fingerprint")), qPrintable(failureReason));
}

void QtSocketFactoryTests::tlsRejectsSmallRsaKey()
{
  // The server presents a 1024-bit RSA certificate; the client must reject it
  // even though its fingerprint is trusted.
  const QString smallCertPath = QFileInfo(m_certPath).absolutePath() + "/small-cert.pem";
  if (!QFile::exists(smallCertPath)) {
    synergy::generatePemSelfSignedCert(smallCertPath, 1024);
  }
  const QList<QSslCertificate> smallCerts = QSslCertificate::fromPath(smallCertPath);
  QVERIFY(!smallCerts.isEmpty());
  FingerprintDatabase db;
  db.addTrusted({QCryptographicHash::Sha256, smallCerts.first().digest(QCryptographicHash::Sha256)});
  const QString dbPath = m_testDir + "/trusted-servers";
  QDir().mkpath(QFileInfo(dbPath).absolutePath());
  QVERIFY(db.write(dbPath));

  // The weak identity is injected directly; no settings mutation needed.
  QtSocketFactory factory(m_events, testTlsConfig(smallCertPath));

  auto listener = factory.createListen(IArchNetwork::AddressFamily::INet, SecurityLevel::EncryptedTestOnly);
  auto *qtListener = dynamic_cast<QtListenSocket *>(listener.get());
  QVERIFY(qtListener != nullptr);

  std::unique_ptr<IDataSocket> serverSocket;
  m_events->addHandler(synergy::EventTypes::ListenSocketConnecting, listener->getEventTarget(), [&](const auto &) {
    if (!serverSocket) {
      serverSocket = listener->accept();
    }
  });

  listener->bind(NetworkAddress("127.0.0.1", 0));
  const quint16 port = qtListener->serverPort();
  QVERIFY(port != 0);

  auto client = factory.create(IArchNetwork::AddressFamily::INet, SecurityLevel::EncryptedTestOnly);
  bool clientConnected = false;
  int failures = 0;
  QString failureReason;
  m_events->addHandler(synergy::EventTypes::DataSocketSecureConnected, client->getEventTarget(), [&](const auto &) {
    clientConnected = true;
  });
  m_events->addHandler(synergy::EventTypes::DataSocketConnectionFailed, client->getEventTarget(), [&](const auto &e) {
    ++failures;
    if (const auto *info = static_cast<IDataSocket::ConnectionFailedInfo *>(e.getData()); info != nullptr) {
      failureReason = QString::fromStdString(info->m_what);
    }
  });

  client->connect(NetworkAddress("127.0.0.1", port));

  QVERIFY(pump([&] { return failures > 0 || clientConnected; }, 20000));
  m_events->addEvent(Event(EventTypes::Quit));
  m_events->loop();
  QCOMPARE(failures, 1);
  QVERIFY(!clientConnected);
  // OpenSSL may reject the weak key before the adapter checks its size.
  // The backend can report the specific error or only the context failure.
  QVERIFY2(
      failureReason.contains(QStringLiteral("key too small")) || failureReason.contains(QStringLiteral("SSL Context")),
      qPrintable(failureReason)
  );
}

void QtSocketFactoryTests::tlsTrustedServerRoundTrip_data()
{
  QTest::addColumn<bool>("requireTrustedClient");
  QTest::addColumn<bool>("trustClient");
  QTest::newRow("server-fingerprint") << false << false;
  QTest::newRow("mutual-fingerprints") << true << true;
  QTest::newRow("unknown-client-fingerprint") << true << false;
}

void QtSocketFactoryTests::tlsTrustedServerRoundTrip()
{
  QFETCH(bool, requireTrustedClient);
  QFETCH(bool, trustClient);
  QTemporaryDir serverDirectory;
  QTemporaryDir clientDirectory;
  QVERIFY(serverDirectory.isValid() && clientDirectory.isValid());
  const auto serverCert = serverDirectory.filePath("server.pem");
  const auto clientCert = clientDirectory.filePath("client.pem");
  QVERIFY(QFile::copy(m_certPath, serverCert));
  synergy::generatePemSelfSignedCert(clientCert, kMinimumRsaBits);

  const QList<QSslCertificate> serverCerts = QSslCertificate::fromPath(serverCert);
  const QList<QSslCertificate> clientCerts = QSslCertificate::fromPath(clientCert);
  QVERIFY(!serverCerts.isEmpty() && !clientCerts.isEmpty());
  const auto serverFingerprint = serverCerts.first().digest(QCryptographicHash::Sha256);
  const auto clientFingerprint = clientCerts.first().digest(QCryptographicHash::Sha256);
  QVERIFY(serverFingerprint != clientFingerprint);

  FingerprintDatabase trustedServers;
  trustedServers.addTrusted({QCryptographicHash::Sha256, serverFingerprint});
  QVERIFY(trustedServers.write(clientDirectory.filePath("trusted-servers")));
  if (trustClient) {
    FingerprintDatabase trustedClients;
    trustedClients.addTrusted({QCryptographicHash::Sha256, clientFingerprint});
    QVERIFY(trustedClients.write(serverDirectory.filePath("trusted-clients")));
  }

  QtSocketFactory serverFactory(m_events, testTlsConfig(serverCert));
  QtSocketFactory clientFactory(m_events, testTlsConfig(clientCert));
  const auto level = requireTrustedClient ? SecurityLevel::PeerAuth : SecurityLevel::EncryptedTestOnly;
  auto listener = serverFactory.createListen(IArchNetwork::AddressFamily::INet, level);
  auto *qtListener = dynamic_cast<QtListenSocket *>(listener.get());
  QVERIFY(qtListener != nullptr);

  std::unique_ptr<IDataSocket> serverSocket;
  bool serverAccepted = false;
  bool serverRejected = false;
  m_events->addHandler(synergy::EventTypes::ListenSocketConnecting, listener->getEventTarget(), [&](const auto &) {
    if (!serverSocket) {
      serverSocket = listener->accept();
      if (serverSocket) {
        m_events->addHandler(
            synergy::EventTypes::ClientListenerAccepted, serverSocket->getEventTarget(),
            [&](const auto &) { serverAccepted = true; }
        );
        m_events->addHandler(
            synergy::EventTypes::ClientListenerDisconnectedOnAccept, serverSocket->getEventTarget(),
            [&](const auto &) { serverRejected = true; }
        );
      }
    }
  });

  listener->bind(NetworkAddress("127.0.0.1", 0));
  const quint16 port = qtListener->serverPort();
  QVERIFY(port != 0);

  auto client = clientFactory.create(IArchNetwork::AddressFamily::INet, level);
  bool clientConnected = false;
  m_events->addHandler(synergy::EventTypes::DataSocketSecureConnected, client->getEventTarget(), [&](const auto &) {
    clientConnected = true;
  });

  NetworkAddress local("127.0.0.1", 0);
  local.resolve();
  client->bind(local);
  client->connect(NetworkAddress("127.0.0.1", port));

  if (requireTrustedClient && !trustClient) {
    QVERIFY(pump([&] { return serverRejected || serverAccepted; }, 5000));
    QVERIFY(serverRejected);
    QVERIFY(!serverAccepted);
    return;
  }
  QVERIFY(pump([&] { return clientConnected && serverAccepted && serverSocket != nullptr; }, 20000));

  // Prove the encrypted channel carries data in both directions.
  std::string received;
  m_events->addHandler(synergy::EventTypes::StreamInputReady, serverSocket->getEventTarget(), [&](const auto &) {
    char buffer[64];
    const auto n = serverSocket->read(buffer, sizeof(buffer));
    received.append(buffer, n);
  });
  client->write("tls ping", 8);
  QVERIFY(pump([&] { return received.size() == 8; }));
  QCOMPARE(received, std::string("tls ping"));

  std::string response;
  m_events->addHandler(synergy::EventTypes::StreamInputReady, client->getEventTarget(), [&](const auto &) {
    char buffer[64];
    const auto n = client->read(buffer, sizeof(buffer));
    response.append(buffer, n);
  });
  serverSocket->write("tls pong", 8);
  QVERIFY(pump([&] { return response.size() == 8; }));
  QCOMPARE(response, std::string("tls pong"));
}

QTEST_MAIN(QtSocketFactoryTests)
