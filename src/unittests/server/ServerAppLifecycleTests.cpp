/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "ProtocolTestSupport.h"
#include "Screen.h"
#include "ServerApp.h"
#include "arch/Arch.h"
#include "base/Log.h"
#include "common/RuntimeContext.h"
#include "ipc/CoreIpcServer.h"
#include "net/QtSocketFactory.h"
#include "net/SocketMultiplexer.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <utility>

namespace {

class LifecycleEvents final : public protocol_test::EventQueue
{
public:
  void addEvent(Event &&event) override
  {
    // The legacy listener can notify from its worker. This fixture never accepts peers.
    if (event.getType() != EventTypes::ListenSocketConnecting)
      protocol_test::EventQueue::addEvent(std::move(event));
  }

  void addHandler(EventTypes type, void *target, const EventHandler &handler) override
  {
    if (type == EventTypes::ServerScreenSwitched) {
      ++switchRegistrations;
      if (!switchHandlers.empty())
        ++overlappingRegistrations;
      switchHandlers.insert(reinterpret_cast<std::uintptr_t>(target));
    }
    protocol_test::EventQueue::addHandler(type, target, handler);
  }

  void removeHandler(EventTypes type, void *target) override
  {
    if (type == EventTypes::ServerScreenSwitched)
      switchHandlers.erase(reinterpret_cast<std::uintptr_t>(target));
    protocol_test::EventQueue::removeHandler(type, target);
  }

  void removeHandlers(void *target) override
  {
    switchHandlers.erase(reinterpret_cast<std::uintptr_t>(target));
    protocol_test::EventQueue::removeHandlers(target);
  }

  std::size_t activeSwitchHandlers() const
  {
    return switchHandlers.size();
  }

  int switchRegistrations = 0;
  int overlappingRegistrations = 0;

private:
  std::set<std::uintptr_t> switchHandlers;
};

class MemoryServerApp final : public ServerApp
{
public:
  explicit MemoryServerApp(LifecycleEvents &eventQueue)
      : ServerApp(&eventQueue, QStringLiteral("server-app-lifecycle-tests")),
        events(eventQueue)
  {
  }

  synergy::Screen *createScreen() override
  {
    ++screenCreations;
    return new synergy::Screen(new protocol_test::PlatformScreen(&events), &events);
  }

  LifecycleEvents &events;
  int screenCreations = 0;
};

void verifyLifecycle()
{
  auto &app = static_cast<MemoryServerApp &>(ServerApp::instance());
  auto &events = app.events;
  const auto cleanup = qScopeGuard([&app] { app.cleanupServer(); });
  app.setSocketMultiplexer(std::make_unique<SocketMultiplexer>());
  app.parseArgs();
  QVERIFY(app.loadConfig(Settings::serverConfigFile()));

  QVERIFY(app.startServer());
  QVERIFY(app.getServerPtr());
  QCOMPARE(events.activeSwitchHandlers(), std::size_t{1});
  QCOMPARE(events.switchRegistrations, 1);

  app.reloadConfig();
  QVERIFY(app.getServerPtr());
  app.forceReconnect();
  app.closeServer(nullptr);
  app.closeClientListener(nullptr);
  app.closePrimaryClient(nullptr);
  app.closeServerScreen(nullptr);
  app.stopRetryTimer();

  QVERIFY(app.startServer());
  QCOMPARE(events.activeSwitchHandlers(), std::size_t{1});
  QCOMPARE(events.switchRegistrations, 1);
  QCOMPARE(app.screenCreations, 1);

  app.handleSuspend();
  QVERIFY(!app.getServerPtr());
  QCOMPARE(events.activeSwitchHandlers(), std::size_t{0});

  app.handleResume();
  QVERIFY(app.getServerPtr());
  QCOMPARE(events.activeSwitchHandlers(), std::size_t{1});
  QCOMPARE(events.switchRegistrations, 2);
  QCOMPARE(app.screenCreations, 1);

  app.resetServer();
  QVERIFY(app.getServerPtr());
  QCOMPARE(events.activeSwitchHandlers(), std::size_t{1});
  QCOMPARE(events.switchRegistrations, 3);
  QCOMPARE(events.overlappingRegistrations, 0);
  QCOMPARE(app.screenCreations, 2);

  app.stopServer();
  QVERIFY(!app.getServerPtr());
  QCOMPARE(events.activeSwitchHandlers(), std::size_t{0});

  app.cleanupServer();
  QVERIFY(!app.getServerPtr());
  QCOMPARE(events.activeSwitchHandlers(), std::size_t{0});
  QCOMPARE(events.timerCount(), std::size_t{0});
}

} // namespace

class ServerAppLifecycleTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void removesScreenSwitchedHandlerAcrossServerLifecycles();
};

void ServerAppLifecycleTests::removesScreenSwitchedHandlerAcrossServerLifecycles()
{
  QVERIFY(synergy::runtime::isIsolatedRuntime());
  const auto root = synergy::runtime::runtimeRoot();
  const auto settingsPath = Settings::userSettingsFile();
  const auto serverConfigPath = QDir(root).filePath(QStringLiteral("server.conf"));
  QVERIFY(QDir().mkpath(QFileInfo(settingsPath).absolutePath()));

  QFile serverConfig(serverConfigPath);
  QVERIFY(serverConfig.open(QIODevice::WriteOnly | QIODevice::NewOnly));
  const QByteArray config("section: screens\n  synthetic-primary:\nend\n");
  QCOMPARE(serverConfig.write(config), qint64{config.size()});
  serverConfig.close();

  const auto primary = QStringLiteral("synthetic-primary");
  const auto loopback = QStringLiteral("127.0.0.1:0");
  QSettings seed(settingsPath, QSettings::IniFormat);
  seed.setValue(Settings::Core::ComputerName, primary);
  seed.setValue(Settings::Core::Interface, loopback);
  seed.setValue(Settings::Core::PreventSleep, false);
  seed.setValue(Settings::Core::EnableEnterCommand, false);
  seed.setValue(Settings::Core::EnableExitCommand, false);
  seed.setValue(Settings::Security::TlsEnabled, false);
  seed.setValue(Settings::Server::ExternalConfig, true);
  seed.setValue(Settings::Server::ExternalConfigFile, serverConfigPath);
  seed.sync();
  QCOMPARE(seed.status(), QSettings::NoError);

  const auto saveSettings = qScopeGuard([] { Settings::save(false); });
  QCOMPARE(Settings::settingsFile(), settingsPath);
  QCOMPARE(Settings::value(Settings::Core::ComputerName).toString(), primary);
  QCOMPARE(Settings::value(Settings::Core::Interface).toString(), loopback);
  QCOMPARE(Settings::serverConfigFile(), serverConfigPath);

  Arch arch;
#ifdef Q_OS_WIN
  arch.init();
#endif
  Log log;
  log.setFilter(LogLevel::Level::Debug);
  qInfo() << "Loopback transport:" << (shouldUseLegacyNetwork() ? "legacy TCP" : "Qt");

  LifecycleEvents events;
  // ServerApp publishes IPC state, but the fixture does not open an IPC endpoint.
  synergy::core::ipc::CoreIpcServer ipc(nullptr);
  MemoryServerApp app(events);
  app.runInner([] {
    verifyLifecycle();
    return 0;
  });
}

int main(int argc, char **argv)
{
  QTemporaryDir fixture;
  if (!fixture.isValid()) {
    qCritical("Could not create the server lifecycle fixture");
    return 1;
  }

  const auto root = QFileInfo(fixture.path()).canonicalFilePath();
  const auto identity = QStringLiteral("ts-server-lifecycle-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
  QString error;
  if (!synergy::runtime::configureIsolatedRuntime({root, identity}, &error)) {
    qCritical().noquote() << error;
    return 1;
  }

  QCoreApplication application(argc, argv);
  ServerAppLifecycleTests tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "ServerAppLifecycleTests.moc"
