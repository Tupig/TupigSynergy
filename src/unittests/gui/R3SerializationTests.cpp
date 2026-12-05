/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */
#include "common/Constants.h"
#include "common/RuntimeContext.h"
#include "common/Settings.h"
#include "common/VersionInfo.h"
#include "gui/Action.h"
#include "gui/Hotkey.h"
#include "gui/config/ServerConfig.h"
#include "gui/core/CoreProcess.h"
#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>
#include <QTranslator>
#include <QUuid>
#include <QtTest>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>

namespace {
class ModeTranslator final : public QTranslator
{
public:
  bool isEmpty() const override
  {
    return false;
  }
  QString translate(const char *context, const char *source, const char *, int) const override
  {
    if (QByteArrayView(context) != "synergy::gui::CoreProcess" && QByteArrayView(context) != "CoreProcess")
      return {};
    if (QByteArrayView(source) == "server")
      return QStringLiteral("服务端");
    if (QByteArrayView(source) == "client")
      return QStringLiteral("客户端");
    return {};
  }
};

struct ExitMessage
{
  QtMsgType type;
  QString text;
};
thread_local QList<ExitMessage> *exitMessages = nullptr;
void captureExitMessage(QtMsgType type, const QMessageLogContext &, const QString &text)
{
  if (exitMessages)
    exitMessages->append({type, text});
}

enum class ExitClassification
{
  Crash,
  IntentionalStop,
  Normal,
  Failure
};

void seedConfig(int type, int direction, int lock, int modifier)
{
  auto &settings = Settings::proxy().get();
  settings.remove("internalConfig");
  settings.beginGroup("internalConfig");
  settings.beginWriteArray("hotkeys", 1);
  settings.setArrayIndex(0);
  KeySequence trigger;
  trigger.appendKey(Qt::Key_Control, Qt::ControlModifier);
  trigger.appendKey(Qt::Key_K, Qt::ControlModifier);
  trigger.saveSettings(settings);
  settings.beginWriteArray("actions", 1);
  settings.setArrayIndex(0);
  KeySequence keys;
  keys.appendKey(Qt::Key_Alt, Qt::AltModifier);
  keys.appendKey(Qt::Key_J, Qt::AltModifier);
  keys.saveSettings(settings);
  settings.setValue(SettingsKeys::ActionType, type);
  settings.setValue(SettingsKeys::SwitchDirection, direction);
  settings.setValue(SettingsKeys::LockToScreen, lock);
  settings.setValue(SettingsKeys::SwitchToScreen, "Studio");
  settings.setValue(SettingsKeys::RestartServer, type == 7);
  settings.endArray();
  settings.endArray();
  settings.beginWriteArray("screens", 1);
  settings.setArrayIndex(0);
  settings.setValue("name", "Test-Server");
  settings.beginWriteArray("modifierArray", 7);
  for (int i = 0; i < 7; ++i) {
    settings.setArrayIndex(i);
    settings.setValue("modifier", i == 0 ? modifier : i);
  }
  settings.endArray();
  settings.endArray();
  settings.endGroup();
  settings.sync();
}
QByteArray readFile(const QString &path)
{
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

struct ServiceIpcPeer
{
  QLocalServer server;
  QList<QByteArray> commands;
  QByteArray helloDetails;
  QByteArray postHello;
  QPointer<QLocalSocket> lastGreetingSocket;
  bool replyToHello = true;
  int greetings = 0;
  int stopsToDrop = 0;

  bool listen(const QString &type)
  {
    const auto name = synergy::runtime::runtimeInstanceKey({}) + '-' + type;
    QFile token(Settings::settingsPath() + '/' + name + ".ipc-token");
    if (!QDir().mkpath(Settings::settingsPath()) || !token.open(QIODevice::WriteOnly) ||
        token.write("test-token") != 10)
      return false;
    token.close();
    server.setSocketOptions(QLocalServer::UserAccessOption);
    QObject::connect(&server, &QLocalServer::newConnection, &server, [this] {
      auto *socket = server.nextPendingConnection();
      QObject::connect(socket, &QLocalSocket::readyRead, &server, [this, socket] {
        while (socket->canReadLine()) {
          const auto line = socket->readLine().trimmed();
          if (line.startsWith("hello=")) {
            const QByteArray expected = QByteArray("hello=") + kVersion + " test-token";
            if (line == expected) {
              ++greetings;
              lastGreetingSocket = socket;
              if (replyToHello)
                socket->write(QByteArray("hello=") + kVersion + helloDetails + '\n' + postHello);
            }
          } else {
            commands.append(line);
            if (line.startsWith("stop=")) {
              if (stopsToDrop > 0) {
                --stopsToDrop;
                socket->disconnectFromServer();
                return;
              }
              socket->write(QByteArray("stopAccepted=") + line.mid(5) + '\n');
            }
          }
        }
      });
    });
    return server.listen(name);
  }
};
} // namespace
class R3SerializationTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void invalidConfigCannotTruncateOrPartiallyWrite_data();
  void invalidConfigCannotTruncateOrPartiallyWrite();
  void validCanonicalEncodings_data();
  void validCanonicalEncodings();
  void ioRefusalPreservesExistingPayload();
  void actualCorePersistenceDoesNotLaunchOrTruncate();
  void actualCoreExitClassification_data();
  void actualCoreExitClassification();
  void desktopArgumentsRemainProtocolTokensAcrossLanguages_data();
  void desktopArgumentsRemainProtocolTokensAcrossLanguages();
  void stopCancelsRetryWithoutRunningProcess_data();
  void stopCancelsRetryWithoutRunningProcess();
#ifdef Q_OS_MACOS
  void updateStopsOnlyTheOwnedDesktopProcess();
#endif
  void serviceStartWaitsForItsCore_data();
  void serviceStartWaitsForItsCore();
  void translatedClientStartsAndStopsOwnedInertChildTenTimes();
  void desktopOutputFramesSplitUtf8AndDrainsTails();
  void coreProcessHelpersAndIpcDispatch();
};
void R3SerializationTests::invalidConfigCannotTruncateOrPartiallyWrite_data()
{
  QTest::addColumn<int>("type");
  QTest::addColumn<int>("direction");
  QTest::addColumn<int>("lock");
  QTest::addColumn<int>("modifier");
  // QTest::newRow 只保存传入的 char 指针，不复制内容；若直接传 qPrintable(临时)，
  // 全表达式结束后指针悬垂。deque 在 push_back 时不移动既有元素，数据行名始终有效。
  std::deque<QByteArray> rowNames;
  const auto rowName = [&rowNames](const char *kind, int value) -> const char * {
    rowNames.push_back(QByteArray(kind) + '-' + QByteArray::number(value));
    return rowNames.back().constData();
  };
  for (int invalid : {-1, 11, 2000000})
    QTest::newRow(rowName("type", invalid)) << invalid << 0 << 0 << 0;
  for (int invalid : {-1, 4, 2000000})
    QTest::newRow(rowName("direction", invalid)) << 4 << invalid << 0 << 0;
  for (int invalid : {-1, 3, 2000000})
    QTest::newRow(rowName("lock", invalid)) << 6 << 0 << invalid << 0;
  for (int invalid : {-2, 7, 2000000})
    QTest::newRow(rowName("modifier", invalid)) << 3 << 0 << 0 << invalid;
}
void R3SerializationTests::invalidConfigCannotTruncateOrPartiallyWrite()
{
  QFETCH(int, type);
  QFETCH(int, direction);
  QFETCH(int, lock);
  QFETCH(int, modifier);
  seedConfig(type, direction, lock, modifier);
  synergy::gui::ServerConfig config;
  QTemporaryDir dir;
  const auto path = dir.filePath("existing.conf");
  const QByteArray sentinel = QByteArray("existing-config\nkeep-exact-bytes") + '\0' + "tail";
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  QCOMPARE(file.write(sentinel), qint64(sentinel.size()));
  file.close();
  QVERIFY(!config.save(path));
  QCOMPARE(readFile(path), sentinel);
  const auto missing = dir.filePath("new.conf");
  QVERIFY(!config.save(missing));
  QVERIFY(!QFile::exists(missing));
  QString output("prefix-must-survive");
  QTextStream stream(&output, QIODevice::Append);
  stream << config;
  QCOMPARE(output, QString("prefix-must-survive"));
  QVERIFY(stream.status() != QTextStream::Ok);
  // Safe summaries must never index out of range for an unknown action.
  const auto &action = std::as_const(config).hotkeys().first().actions().first();
  if (type < 0 || type > 10)
    QVERIFY(action.text().isEmpty());
}
void R3SerializationTests::validCanonicalEncodings_data()
{
  QTest::addColumn<int>("type");
  QTest::addColumn<int>("direction");
  QTest::addColumn<int>("lock");
  QTest::addColumn<QString>("expected");
  const char *commands[]{
      "keyDown(Alt+j,*)",
      "keyUp(Alt+j,*)",
      "keystroke(Alt+j,*)",
      "switchToScreen(Studio)",
      "switchInDirection(left)",
      "switchToNextScreen",
      "lockCursorToScreen(toggle)",
      "restartServer",
      "mouseDown",
      "mouseUp",
      "mousebutton"
  };
  for (int type = 0; type <= 10; ++type)
    QTest::newRow(qPrintable(QStringLiteral("legacy-valid-%1").arg(type)))
        << type << 0 << 0 << QString::fromLatin1(commands[type]);
  const char *directions[]{"left", "right", "up", "down"};
  for (int direction = 0; direction < 4; ++direction)
    QTest::newRow(
        directions[direction]
    ) << 4
      << direction << 0 << QStringLiteral("switchInDirection(%1)").arg(QString::fromLatin1(directions[direction]));
  const char *locks[]{"toggle", "on", "off"};
  for (int lock = 0; lock < 3; ++lock)
    QTest::newRow(locks[lock]) << 6 << 0 << lock
                               << QStringLiteral("lockCursorToScreen(%1)").arg(QString::fromLatin1(locks[lock]));
  QTest::newRow("irrelevant-invalid-fields-preserved") << 3 << -70 << 99 << QString("switchToScreen(Studio)");
}
void R3SerializationTests::validCanonicalEncodings()
{
  QFETCH(int, type);
  QFETCH(int, direction);
  QFETCH(int, lock);
  QFETCH(QString, expected);
  seedConfig(type, direction, lock, -1);
  synergy::gui::ServerConfig config;
  QCOMPARE(std::as_const(config).hotkeys().size(), 1);
  QCOMPARE(std::as_const(config).hotkeys().first().actions().size(), 1);
  const auto &action = std::as_const(config).hotkeys().first().actions().first();
  QCOMPARE(action.text(), expected);
  QString actionBytes;
  QTextStream actionStream(&actionBytes);
  actionStream << action;
  QCOMPARE(actionBytes, expected);
  QTemporaryDir dir;
  const auto path = dir.filePath("valid.conf");
  QVERIFY(config.save(path));
  QFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
  const auto bytes = file.readAll();
  QVERIFY(bytes.startsWith("section: screens\n"));
  QVERIFY(bytes.contains(expected.toUtf8()));
  QVERIFY(bytes.endsWith("end\n\n"));
}
void R3SerializationTests::ioRefusalPreservesExistingPayload()
{
  seedConfig(3, 0, 0, 0);
  synergy::gui::ServerConfig config;
  QTemporaryDir dir;
  const auto targetDirectory = dir.filePath("occupied.conf");
  QVERIFY(QDir().mkpath(targetDirectory));
  const auto sentinelPath = targetDirectory + "/existing.conf";
  QFile sentinel(sentinelPath);
  QVERIFY(sentinel.open(QIODevice::WriteOnly));
  const QByteArray bytes("retain-on-io-refusal\n");
  QCOMPARE(sentinel.write(bytes), qint64(bytes.size()));
  sentinel.close();
  // Deterministic open/commit refusal, not a short-write fault injection.
  QVERIFY(!config.save(targetDirectory));
  QCOMPARE(readFile(sentinelPath), bytes);
  QVERIFY(QFileInfo(targetDirectory).isDir());
  const auto missingParent = dir.filePath("absent-parent/output.conf");
  QVERIFY(!config.save(missingParent));
  QVERIFY(!QFile::exists(missingParent));
  QCOMPARE(readFile(sentinelPath), bytes);
}
void R3SerializationTests::actualCorePersistenceDoesNotLaunchOrTruncate()
{
  seedConfig(-1, 0, 0, 0);
  synergy::gui::ServerConfig config;
  Settings::setValue(Settings::Server::ExternalConfig, false);
  Settings::setValue(Settings::Core::ProcessMode, QVariant::fromValue(Settings::ProcessMode::Desktop));
  const auto path = Settings::defaultValue(Settings::Server::ExternalConfigFile).toString();
  QVERIFY(path.startsWith(QDir::tempPath()) || path.startsWith(QFileInfo(QDir::tempPath()).canonicalFilePath()));
  QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  const QByteArray sentinel("existing-core-config\n");
  QCOMPARE(file.write(sentinel), qint64(sentinel.size()));
  file.close();
  synergy::gui::CoreProcess core(config);
  const auto initial = core.processState();
  QSignalSpy changed(&core, &synergy::gui::CoreProcess::processStateChanged);
  // Narrow friend access invokes the exact production persistence helper only.
  const auto result = core.persistServerConfig();
  QVERIFY(!result.first);
  QCOMPARE(result.second, path);
  QCOMPARE(readFile(path), sentinel);
  QCOMPARE(core.processState(), initial);
  QCOMPARE(changed.count(), 0);
  QVERIFY(core.findChildren<QProcess *>().isEmpty());
}

void R3SerializationTests::actualCoreExitClassification_data()
{
  using State = synergy::core::ProcessState;
  using Classification = ExitClassification;
  QTest::addColumn<int>("initialState");
  QTest::addColumn<int>("rawExitCode");
  QTest::addColumn<int>("exitStatus");
  QTest::addColumn<bool>("stableUptime");
  QTest::addColumn<int>("expectedState");
  QTest::addColumn<bool>("expectedRetry");
  QTest::addColumn<int>("expectedInterval");
  QTest::addColumn<int>("expectedNextDelay");
  QTest::addColumn<int>("expectedClassification");
  struct Row
  {
    const char *name;
    State initial;
    int code;
    QProcess::ExitStatus status;
    bool stable;
    State expected;
    bool retry;
    int interval;
    int nextDelay;
    Classification classification;
  };
  // No raw 5 row: the unfixed handler could contact the fixed live core IPC.
  const Row rows[]{
      {"crash-stopped-0", State::Stopped, 0, QProcess::CrashExit, false, State::Stopped, false, 0, 2000,
       Classification::Crash},
      {"crash-stopped-9", State::Stopped, 9, QProcess::CrashExit, false, State::Stopped, false, 0, 2000,
       Classification::Crash},
      {"crash-started-0", State::Started, 0, QProcess::CrashExit, false, State::Stopped, false, 0, 2000,
       Classification::Crash},
      {"crash-started-9", State::Started, 9, QProcess::CrashExit, false, State::Stopped, false, 0, 2000,
       Classification::Crash},
      {"crash-stopping-0", State::Stopping, 0, QProcess::CrashExit, false, State::Stopped, false, 0, 2000,
       Classification::IntentionalStop},
      {"crash-stopping-9", State::Stopping, 9, QProcess::CrashExit, false, State::Stopped, false, 0, 2000,
       Classification::IntentionalStop},
      {"normal-stopped-0", State::Stopped, 0, QProcess::NormalExit, false, State::Stopped, false, 0, 2000,
       Classification::Normal},
      {"normal-started-recent-0", State::Started, 0, QProcess::NormalExit, false, State::RetryPending, true, 2000, 4000,
       Classification::Normal},
      {"normal-started-stable-0", State::Started, 0, QProcess::NormalExit, true, State::RetryPending, true, 1000, 2000,
       Classification::Normal},
      {"normal-stopping-0", State::Stopping, 0, QProcess::NormalExit, false, State::Stopped, false, 0, 2000,
       Classification::IntentionalStop},
      {"normal-stopped-9", State::Stopped, 9, QProcess::NormalExit, false, State::Stopped, false, 0, 2000,
       Classification::Failure},
      {"normal-started-9", State::Started, 9, QProcess::NormalExit, false, State::Stopped, false, 0, 2000,
       Classification::Failure},
      {"normal-stopping-9", State::Stopping, 9, QProcess::NormalExit, false, State::Stopped, false, 0, 2000,
       Classification::IntentionalStop},
  };
  for (const auto &row : rows)
    QTest::newRow(row.name) << int(row.initial) << row.code << int(row.status) << row.stable << int(row.expected)
                            << row.retry << row.interval << row.nextDelay << int(row.classification);
}

void R3SerializationTests::actualCoreExitClassification()
{
  QFETCH(int, initialState);
  QFETCH(int, rawExitCode);
  QFETCH(int, exitStatus);
  QFETCH(bool, stableUptime);
  QFETCH(int, expectedState);
  QFETCH(bool, expectedRetry);
  QFETCH(int, expectedInterval);
  QFETCH(int, expectedNextDelay);
  QFETCH(int, expectedClassification);
  using State = synergy::core::ProcessState;
  synergy::gui::ServerConfig config;
  synergy::gui::CoreProcess core(config);
  const auto stopRetryOnExit = qScopeGuard([&] { core.m_retryTimer.stop(); });
  core.m_processState = State(initialState);
  core.m_connectionState = synergy::core::ConnectionState::Connected;
  core.m_retryDelayMs = 2000;
  core.m_startedAt = std::chrono::steady_clock::now() - std::chrono::seconds(stableUptime ? 11 : 0);
  core.m_retryTimer.setSingleShot(true);
  core.m_retryTimer.start(60000);
  const bool seededTimerActive = core.m_retryTimer.isActive();
  QList<ExitMessage> messages;
  State observedState = State::Stopped;
  auto observedConnection = synergy::core::ConnectionState::Disconnected;
  int observedNextDelay = 0;
  bool retryActive = false;
  int retryInterval = 0;
  {
    // Capture only the handler, not constructor diagnostics about an absent
    // core binary next to this unit executable. No process or IPC is started.
    auto *previousMessages = exitMessages;
    exitMessages = &messages;
    const auto previousHandler = qInstallMessageHandler(captureExitMessage);
    const auto restoreMessages = qScopeGuard([&] {
      qInstallMessageHandler(previousHandler);
      exitMessages = previousMessages;
    });
    core.onProcessFinished(rawExitCode, QProcess::ExitStatus(exitStatus));
    observedState = core.processState();
    observedConnection = core.connectionState();
    observedNextDelay = core.m_retryDelayMs;
    retryInterval = core.m_retryTimer.interval();
    retryActive = core.m_retryTimer.isActive();
    core.m_retryTimer.stop();
  }
  // Every timer is stopped and the message handler restored before assertions.
  const auto hasMessage = [&](QtMsgType type, const QString &text) {
    return std::any_of(messages.cbegin(), messages.cend(), [&](const auto &message) {
      return message.type == type && message.text == text;
    });
  };
  const auto hasText = [&](const QString &text) {
    return std::any_of(messages.cbegin(), messages.cend(), [&](const auto &message) {
      return message.text.contains(text);
    });
  };
  QStringList observed;
  for (const auto &message : messages)
    observed.append(QStringLiteral("%1:%2").arg(int(message.type)).arg(message.text));
  qInfo().noquote() << "CE1 handler observation" << QTest::currentDataTag() << "state" << int(observedState)
                    << "retry-active-before-stop" << retryActive << "retry-interval" << retryInterval << "next-delay"
                    << observedNextDelay << observed;
  QVERIFY(seededTimerActive);
  QVERIFY(!core.m_retryTimer.isActive());
  QCOMPARE(observedState, State(expectedState));
  QCOMPARE(observedConnection, synergy::core::ConnectionState::Disconnected);
  QCOMPARE(retryActive, expectedRetry);
  if (expectedRetry)
    QCOMPARE(retryInterval, expectedInterval);
  QCOMPARE(observedNextDelay, expectedNextDelay);
  const auto classification = ExitClassification(expectedClassification);
  QCOMPARE(
      hasMessage(QtWarningMsg, QStringLiteral("The desktop process crashed")),
      classification == ExitClassification::Crash
  );
  QCOMPARE(
      hasMessage(QtDebugMsg, QStringLiteral("desktop process exited normally")),
      classification == ExitClassification::Normal
  );
  QCOMPARE(
      hasMessage(QtWarningMsg, QStringLiteral("The desktop process exited with code: 9")),
      classification == ExitClassification::Failure
  );
  QCOMPARE(
      hasMessage(QtInfoMsg, QStringLiteral("The core desktop process stopped")),
      classification == ExitClassification::IntentionalStop
  );
  QCOMPARE(hasText(QStringLiteral("retrying")), expectedRetry);
  QVERIFY(!hasText(QStringLiteral("Checking the existing core")));
  QVERIFY(core.m_process == nullptr);
  QVERIFY(core.findChildren<QProcess *>().isEmpty());
}

void R3SerializationTests::desktopArgumentsRemainProtocolTokensAcrossLanguages_data()
{
  QTest::addColumn<bool>("server");
  QTest::newRow("server") << true;
  QTest::newRow("client") << false;
}

void R3SerializationTests::desktopArgumentsRemainProtocolTokensAcrossLanguages()
{
  QFETCH(bool, server);
  ModeTranslator translator;
  const auto previousSettings = Settings::settingsFile();
  const auto restoreSettings = qScopeGuard([&] { Settings::setSettingsFile(previousSettings); });
  const auto settingsPath = synergy::runtime::runtimeRoot() + QStringLiteral("/user/参数 %1 配置.conf");
  Settings::setSettingsFile(settingsPath);
  synergy::gui::ServerConfig config;
  synergy::gui::CoreProcess core(config);
  core.setMode(server ? Settings::CoreMode::Server : Settings::CoreMode::Client);
  const QStringList expected{
#ifdef Q_OS_WIN
      QString::fromLatin1(kWindowsCoreArgument),
#endif
      server ? QStringLiteral("server") : QStringLiteral("client"), QStringLiteral("--settings"), settingsPath
  };
  const auto english = core.desktopProcessArguments();
  QCOMPARE(english, expected);
  QVERIFY(QCoreApplication::installTranslator(&translator));
  const auto removeTranslator = qScopeGuard([&] { QCoreApplication::removeTranslator(&translator); });
  const char *modeLabel = server ? "server" : "client";
  QCOMPARE(synergy::gui::CoreProcess::tr(modeLabel), server ? QStringLiteral("服务端") : QStringLiteral("客户端"));
  QCOMPARE(core.desktopProcessArguments(), expected);
  QCOMPARE(Settings::settingsFile(), settingsPath);
  QCOMPARE(core.processState(), synergy::core::ProcessState::Stopped);
  QVERIFY(core.m_process == nullptr);
  QVERIFY(core.m_coreIpcClient == nullptr);
  QVERIFY(core.findChildren<QProcess *>().isEmpty());
}

void R3SerializationTests::stopCancelsRetryWithoutRunningProcess_data()
{
  QTest::addColumn<bool>("hasProcessObject");
  QTest::newRow("not-running-process") << true;
  QTest::newRow("null-process") << false;
}

void R3SerializationTests::stopCancelsRetryWithoutRunningProcess()
{
  QFETCH(bool, hasProcessObject);
  synergy::gui::ServerConfig config;
  synergy::gui::CoreProcess core(config);
  const auto stopRetryOnExit = qScopeGuard([&] { core.m_retryTimer.stop(); });
  core.m_processState = synergy::core::ProcessState::RetryPending;
  core.m_connectionState = synergy::core::ConnectionState::Connected;
  core.m_lastProcessMode = Settings::ProcessMode::Desktop;
  if (hasProcessObject) {
    // Reproduce the stale NotRunning handle without launching any process or sharing session.
    core.m_process = new QProcess(&core);
    QCOMPARE(core.m_process->state(), QProcess::NotRunning);
    QCOMPARE(core.m_process->processId(), qint64(0));
  }
  core.m_retryTimer.setSingleShot(true);
  core.m_retryTimer.start(60000);
  QVERIFY(core.m_retryTimer.isActive());
  core.stop(Settings::ProcessMode::Desktop);
  const auto observedState = core.processState();
  const auto observedConnection = core.connectionState();
  const bool retryActiveAfterStop = core.m_retryTimer.isActive();
  // Make a failing pre-fix test safe before making assertions or pumping any events.
  core.m_retryTimer.stop();
  QVERIFY(!retryActiveAfterStop);
  QCOMPARE(observedState, synergy::core::ProcessState::Stopped);
  QCOMPARE(observedConnection, synergy::core::ConnectionState::Disconnected);
  QVERIFY(core.m_coreIpcClient == nullptr);
  for (auto *process : core.findChildren<QProcess *>()) {
    QCOMPARE(process->state(), QProcess::NotRunning);
    QCOMPARE(process->processId(), qint64(0));
    QVERIFY(process->program().isEmpty());
  }
}

#ifdef Q_OS_MACOS
void R3SerializationTests::updateStopsOnlyTheOwnedDesktopProcess()
{
  synergy::gui::ServerConfig config;
  synergy::gui::CoreProcess core(config);
  core.m_lastProcessMode = Settings::ProcessMode::Desktop;
  core.m_processState = synergy::core::ProcessState::Started;
  core.m_process = new QProcess(&core);
  core.m_process->start(QStringLiteral("/bin/sleep"), {QStringLiteral("30")});
  QVERIFY(core.m_process->waitForStarted(2000));
  QProcess unrelated;
  unrelated.start(QStringLiteral("/bin/sleep"), {QStringLiteral("30")});
  QVERIFY(unrelated.waitForStarted(2000));
  const auto stopUnrelated = qScopeGuard([&] {
    unrelated.terminate();
    unrelated.waitForFinished(2000);
  });

  core.m_retryTimer.start(60000);
  QVERIFY(core.stopDesktopForUpdate());
  QCOMPARE(core.m_process->state(), QProcess::NotRunning);
  QCOMPARE(core.processState(), synergy::core::ProcessState::Stopped);
  QVERIFY(!core.m_retryTimer.isActive());
  QCOMPARE(unrelated.state(), QProcess::Running);
}
#endif

void R3SerializationTests::serviceStartWaitsForItsCore_data()
{
  QTest::addColumn<QString>("scenario");
  QTest::newRow("matching-core") << QStringLiteral("ready");
  QTest::newRow("cancel-before-daemon-handshake") << QStringLiteral("cancel-pending");
  QTest::newRow("cancel-after-daemon-send") << QStringLiteral("cancel-sent");
  QTest::newRow("no-matching-core") << QStringLiteral("timeout");
}

void R3SerializationTests::serviceStartWaitsForItsCore()
{
  using synergy::core::ConnectionState;
  using synergy::core::ProcessState;
  using CoreProcess = synergy::gui::CoreProcess;
  QFETCH(QString, scenario);

  ServiceIpcPeer daemon;
  ServiceIpcPeer child;
  daemon.replyToHello = scenario != QStringLiteral("cancel-pending");
  child.helloDetails = " legacy-core";
  child.postHello = "connectionState=Connected\nserverBindAddress=192.0.2.10\n";
  QVERIFY(daemon.listen(QStringLiteral("daemon")));
  QVERIFY(child.listen(QStringLiteral("core")));

  synergy::gui::ServerConfig config;
  CoreProcess core(config);
  core.setMode(Settings::CoreMode::Client);
  QSignalSpy errors(&core, &CoreProcess::error);
  QSignalSpy boundAddress(&core, &CoreProcess::serverBindAddressChanged);
  core.start(Settings::ProcessMode::Service);
  QCOMPARE(core.processState(), ProcessState::Starting);
  QCOMPARE(core.connectionState(), ConnectionState::Connecting);

  const auto sentStart = [&daemon] {
    for (const auto &command : daemon.commands) {
      if (command == "start" || command.startsWith("start="))
        return command;
    }
    return QByteArray();
  };
  if (!daemon.replyToHello) {
    QTRY_COMPARE(daemon.greetings, 1);
    core.stop(Settings::ProcessMode::Service);
    QVERIFY(daemon.lastGreetingSocket);
    daemon.lastGreetingSocket->write(QByteArray("hello=") + kVersion + '\n');
    QTest::qWait(100);
    QVERIFY(sentStart().isEmpty());
    QCOMPARE(core.processState(), ProcessState::Stopped);
    QCOMPARE(core.connectionState(), ConnectionState::Disconnected);
    QCOMPARE(errors.count(), 0);
    return;
  }

  QTRY_VERIFY(!sentStart().isEmpty());
  QCOMPARE(core.processState(), ProcessState::Starting);
  const auto args = sentStart().mid(sizeof("start=") - 1);
  const auto separator = args.indexOf(' ');
  QVERIFY(separator > 0);
  const auto launchId = args.left(separator);
  QCOMPARE(QString::fromUtf8(args.mid(separator + 1)), QFileInfo(Settings::settingsFile()).fileName());
  QVERIFY(!QUuid(QString::fromLatin1(launchId)).isNull());
  QTRY_VERIFY(child.greetings >= 1);
  QCOMPARE(core.processState(), ProcessState::Starting);
  QCOMPARE(core.connectionState(), ConnectionState::Connecting);
  QCOMPARE(boundAddress.count(), 0);

  if (scenario == QStringLiteral("ready")) {
    child.helloDetails = ' ' + launchId;
    QTRY_COMPARE(core.processState(), ProcessState::Started);
    QTRY_COMPARE(core.connectionState(), ConnectionState::Connected);
    QCOMPARE(boundAddress.count(), 1);
    QCOMPARE(boundAddress.first().first().toString(), QStringLiteral("192.0.2.10"));

    QVERIFY(child.lastGreetingSocket);
    const auto greetings = child.greetings;
    child.lastGreetingSocket->disconnectFromServer();
    QTRY_COMPARE(core.connectionState(), ConnectionState::Disconnected);
    QTRY_VERIFY(child.greetings > greetings);
    QTRY_COMPARE(core.connectionState(), ConnectionState::Connected);
    QCOMPARE(core.processState(), ProcessState::Started);
    QCOMPARE(daemon.commands.count(sentStart()), 1);
    core.stop(Settings::ProcessMode::Service);
    QTRY_VERIFY(daemon.commands.contains("stop=" + launchId));
    QTRY_VERIFY(core.m_pendingServiceStop.isEmpty());
    QCOMPARE(core.processState(), ProcessState::Stopped);
    QCOMPARE(core.connectionState(), ConnectionState::Disconnected);
    QCOMPARE(boundAddress.last().first().toString(), QString());
    QCOMPARE(errors.count(), 0);
    return;
  }

  if (scenario == QStringLiteral("cancel-sent")) {
    daemon.stopsToDrop = 1;
    core.stop(Settings::ProcessMode::Service);
    QCOMPARE(core.processState(), ProcessState::Stopping);
  } else {
    QCOMPARE(core.m_serviceStartTimer.interval(), 20000);
    core.m_serviceStartTimer.start(100);
    QTRY_COMPARE(errors.count(), 1);
  }
  const int expectedStopWrites = scenario == QStringLiteral("cancel-sent") ? 2 : 1;
  QTRY_VERIFY(daemon.commands.count("stop=" + launchId) >= expectedStopWrites);
  QTRY_VERIFY(core.m_pendingServiceStop.isEmpty());
  QVERIFY(!core.m_serviceCancelTimer.isActive());
  QCOMPARE(core.processState(), ProcessState::Stopped);
  QCOMPARE(core.connectionState(), ConnectionState::Disconnected);
  if (scenario == QStringLiteral("cancel-sent"))
    QCOMPARE(errors.count(), 0);
}

void R3SerializationTests::translatedClientStartsAndStopsOwnedInertChildTenTimes()
{
  ModeTranslator translator;
  QVERIFY(QCoreApplication::installTranslator(&translator));
  const auto removeTranslator = qScopeGuard([&] { QCoreApplication::removeTranslator(&translator); });
  QCOMPARE(synergy::gui::CoreProcess::tr("client"), QStringLiteral("客户端"));
  const auto previousSettings = Settings::settingsFile();
  const auto restoreSettings = qScopeGuard([&] { Settings::setSettingsFile(previousSettings); });
  const auto settingsPath = synergy::runtime::runtimeRoot() + QStringLiteral("/user/惰性子进程 %1 配置.conf");
  Settings::setSettingsFile(settingsPath);
  const auto previousChildMode = qgetenv("SYNERGY_R3_INERT_CORE_CHILD");
  const auto previousChildSettings = qgetenv("SYNERGY_R3_INERT_CORE_SETTINGS");
  const auto restoreEnvironment = qScopeGuard([&] {
    const auto restore = [](const char *name, const QByteArray &value) {
      if (value.isNull())
        qunsetenv(name);
      else
        qputenv(name, value);
    };
    restore("SYNERGY_R3_INERT_CORE_CHILD", previousChildMode);
    restore("SYNERGY_R3_INERT_CORE_SETTINGS", previousChildSettings);
  });
  qputenv("SYNERGY_R3_INERT_CORE_CHILD", "1");
  QVERIFY(qputenv("SYNERGY_R3_INERT_CORE_SETTINGS", settingsPath.toUtf8().toHex()));
  const auto executable = QCoreApplication::applicationFilePath();
  // The existing macOS dev-path guard must bypass notification authorization for this unit executable.
  QVERIFY(!executable.contains(QStringLiteral("Applications/TuPig Synergy.app")));
  for (int cycle = 0; cycle < 10; ++cycle) {
    synergy::gui::ServerConfig config;
    synergy::gui::CoreProcess core(config);
    core.setMode(Settings::CoreMode::Client);
    core.m_appPath = executable;
    const auto reapChild = qScopeGuard([&] {
      core.m_retryTimer.stop();
      if (core.m_process) {
        core.m_process->disconnect(&core);
        if (core.m_process->state() != QProcess::NotRunning) {
          core.m_process->kill();
          core.m_process->waitForFinished(5000);
        }
      }
    });
    QSignalSpy output(&core, &synergy::gui::CoreProcess::logLine);
    core.start(Settings::ProcessMode::Desktop);
    // This case covers the desktop child lifecycle. Service IPC uses separate
    // isolated peers in serviceStartWaitsForItsCore.
    core.m_coreIpcTimer.stop();
    QCOMPARE(core.processState(), synergy::core::ProcessState::Started);
    QVERIFY(core.m_process);
    QCOMPARE(core.m_process->state(), QProcess::Running);
    const QStringList expectedArguments{
#ifdef Q_OS_WIN
        QString::fromLatin1(kWindowsCoreArgument),
#endif
        QStringLiteral("client"), QStringLiteral("--settings"), settingsPath
    };
    QCOMPARE(core.m_process->arguments(), expectedArguments);
    QCOMPARE(core.m_process->write("R", 1), qint64(1));
    if (core.m_process->bytesToWrite() > 0)
      QVERIFY(core.m_process->waitForBytesWritten(2000));
    const auto hasValidatedArguments = [&output] {
      return std::any_of(output.cbegin(), output.cend(), [](const auto &record) {
        return record.first().toString() == QStringLiteral("R3-INERT client settings-ok");
      });
    };
    QTRY_VERIFY_WITH_TIMEOUT(hasValidatedArguments(), 4000);
    QVERIFY(core.m_coreIpcClient == nullptr);
    core.stop(Settings::ProcessMode::Desktop);
    QTRY_COMPARE(core.processState(), synergy::core::ProcessState::Stopped);
    QCOMPARE(core.connectionState(), synergy::core::ConnectionState::Disconnected);
    QCOMPARE(core.m_process->state(), QProcess::NotRunning);
    QCOMPARE(core.m_process->processId(), qint64(0));
    QVERIFY(!core.m_retryTimer.isActive());
    QVERIFY(core.m_coreIpcClient == nullptr);
    qInfo() << "INERT1 cycle" << cycle + 1 << "literal-client-and-settings-validated; stopped; no-core-ipc";
  }
}

void R3SerializationTests::desktopOutputFramesSplitUtf8AndDrainsTails()
{
  const auto previousChildMode = qgetenv("SYNERGY_R3_LOG_FRAMING_CHILD");
  const auto restoreEnvironment = qScopeGuard([previousChildMode] {
    if (previousChildMode.isNull())
      qunsetenv("SYNERGY_R3_LOG_FRAMING_CHILD");
    else
      qputenv("SYNERGY_R3_LOG_FRAMING_CHILD", previousChildMode);
  });
  qputenv("SYNERGY_R3_LOG_FRAMING_CHILD", "1");

  synergy::gui::ServerConfig config;
  synergy::gui::CoreProcess core(config);
  core.setMode(Settings::CoreMode::Client);
  core.m_appPath = QCoreApplication::applicationFilePath();
  QSignalSpy output(&core, &synergy::gui::CoreProcess::logLine);
  core.start(Settings::ProcessMode::Desktop);
  core.m_coreIpcTimer.stop();
  QVERIFY(core.m_process);
  QTRY_VERIFY_WITH_TIMEOUT(core.m_process->state() == QProcess::NotRunning, 4000);
  QTRY_COMPARE_WITH_TIMEOUT(output.count(), 3, 1000);

  QStringList records;
  for (const auto &record : output)
    records.append(record.first().toString());
  records.sort();
  QCOMPARE(records, (QStringList{QStringLiteral("R3-ERR-中文"), QStringLiteral("R3-TAIL"), QStringLiteral("R3-中😀")}));
}

void R3SerializationTests::coreProcessHelpersAndIpcDispatch()
{
  synergy::gui::ServerConfig config;
  synergy::gui::CoreProcess core(config);

  QCOMPARE(synergy::gui::CoreProcess::processModeToString(Settings::ProcessMode::Desktop), QStringLiteral("desktop"));
  QCOMPARE(synergy::gui::CoreProcess::processModeToString(Settings::ProcessMode::Service), QStringLiteral("service"));
  QCOMPARE(
      synergy::gui::CoreProcess::processStateToString(synergy::core::ProcessState::Starting), QStringLiteral("starting")
  );
  QCOMPARE(
      synergy::gui::CoreProcess::processStateToString(synergy::core::ProcessState::Stopped), QStringLiteral("stopped")
  );
  QCOMPARE(
      synergy::gui::CoreProcess::makeQuotedArgs(
          QStringLiteral("/tmp/app"), {QStringLiteral("--settings"), QStringLiteral("/tmp/a b.conf")}
      ),
      QStringLiteral("/tmp/app --settings \"/tmp/a b.conf\"")
  );
  QCOMPARE(synergy::gui::CoreProcess::wrapIpv6(QStringLiteral("::1")), QStringLiteral("[::1]"));
  QCOMPARE(synergy::gui::CoreProcess::wrapIpv6(QStringLiteral("[::1]")), QStringLiteral("[::1]"));
  QCOMPARE(synergy::gui::CoreProcess::wrapIpv6(QStringLiteral("192.0.2.1")), QStringLiteral("192.0.2.1"));
  QCOMPARE(core.correctedAddress(QStringLiteral("  2001:db8::1  ")), QStringLiteral("[2001:db8::1]"));

  QSignalSpy secure(&core, &synergy::gui::CoreProcess::secureSocket);
  QSignalSpy securityLevel(&core, &synergy::gui::CoreProcess::securityLevelChanged);
  QVERIFY(!core.checkSecureSocket(QStringLiteral("no protocol marker")));
  QCOMPARE(secure.count(), 0);
  QVERIFY(core.checkSecureSocket(QStringLiteral("network encryption protocol: TLSv1.3")));
  QCOMPARE(secure.count(), 1);
  QCOMPARE(securityLevel.count(), 1);
  QCOMPARE(securityLevel.first().first().toString(), QStringLiteral("TLSv1.3"));
  QVERIFY(core.checkSecureSocket(QStringLiteral("network encryption protocol: TLSv1.3")));
  QCOMPARE(secure.count(), 2);
  QCOMPARE(securityLevel.count(), 1);

  QSignalSpy connectionState(&core, &synergy::gui::CoreProcess::connectionStateChanged);
  QSignalSpy processState(&core, &synergy::gui::CoreProcess::processStateChanged);
  QSignalSpy clients(&core, &synergy::gui::CoreProcess::connectedClientsChanged);
  QSignalSpy bindAddress(&core, &synergy::gui::CoreProcess::serverBindAddressChanged);
  QSignalSpy unrecognised(&core, &synergy::gui::CoreProcess::unrecognisedClient);
  QSignalSpy refused(&core, &synergy::gui::CoreProcess::connectionRefused);
  QSignalSpy retry(&core, &synergy::gui::CoreProcess::retryIn);
  QSignalSpy fingerprint(&core, &synergy::gui::CoreProcess::peerFingerprint);
  QSignalSpy layouts(&core, &synergy::gui::CoreProcess::missingKeyboardLayouts);
  QSignalSpy output(&core, &synergy::gui::CoreProcess::logLine);

  core.onCoreIpcMessageReceived(QStringLiteral("connectionState"), QStringLiteral("Connected"));
  QCOMPARE(core.connectionState(), synergy::core::ConnectionState::Connected);
  QCOMPARE(connectionState.count(), 1);
  core.onCoreIpcMessageReceived(QStringLiteral("connectionState"), QStringLiteral("not-a-state"));
  QCOMPARE(core.connectionState(), synergy::core::ConnectionState::Connected);
  QCOMPARE(connectionState.count(), 1);

  core.onCoreIpcMessageReceived(QStringLiteral("connectedClients"), QString());
  QCOMPARE(clients.count(), 1);
  QVERIFY(clients.first().first().toStringList().isEmpty());
  core.onCoreIpcMessageReceived(QStringLiteral("connectedClients"), QStringLiteral("alpha,beta"));
  QCOMPARE(clients.count(), 2);
  QCOMPARE(clients.last().first().toStringList(), QStringList({QStringLiteral("alpha"), QStringLiteral("beta")}));

  core.onCoreIpcMessageReceived(QStringLiteral("serverBindAddress"), QStringLiteral("192.0.2.10"));
  QCOMPARE(bindAddress.count(), 1);
  QCOMPARE(bindAddress.first().first().toString(), QStringLiteral("192.0.2.10"));

  core.onCoreIpcMessageReceived(QStringLiteral("secureSocket"), QStringLiteral("TLSv1.3"));
  QCOMPARE(secure.count(), 3);
  QCOMPARE(securityLevel.count(), 1);
  core.onCoreIpcMessageReceived(QStringLiteral("secureSocket"), QStringLiteral("TLSv1.2"));
  QCOMPARE(secure.count(), 4);
  QCOMPARE(securityLevel.count(), 2);
  QCOMPARE(securityLevel.last().first().toString(), QStringLiteral("TLSv1.2"));

  core.onCoreIpcMessageReceived(QStringLiteral("unrecognisedClient"), QStringLiteral("peer"));
  QCOMPARE(unrecognised.count(), 1);
  QCOMPARE(unrecognised.first().first().toString(), QStringLiteral("peer"));

  core.onCoreIpcMessageReceived(QStringLiteral("connectionRefused"), QStringLiteral("ProtocolError"));
  QCOMPARE(refused.count(), 1);
  QCOMPARE(
      refused.first().first().value<synergy::core::ConnectionRefusal>(), synergy::core::ConnectionRefusal::ProtocolError
  );
  core.onCoreIpcMessageReceived(QStringLiteral("connectionRefused"), QStringLiteral("not-a-reason"));
  QCOMPARE(refused.count(), 1);

  core.onCoreIpcMessageReceived(QStringLiteral("retryIn"), QStringLiteral("42"));
  QCOMPARE(retry.count(), 1);
  QCOMPARE(retry.first().first().toInt(), 42);
  core.onCoreIpcMessageReceived(QStringLiteral("peerFingerprint"), QStringLiteral("fingerprint"));
  QCOMPARE(fingerprint.count(), 1);
  QCOMPARE(fingerprint.first().first().toString(), QStringLiteral("fingerprint"));
  core.onCoreIpcMessageReceived(QStringLiteral("missingKeyboardLayouts"), QStringLiteral("en,fr"));
  QCOMPARE(layouts.count(), 1);
  QCOMPARE(layouts.first().first().toString(), QStringLiteral("en,fr"));

  core.handleLogLines(QStringLiteral("\nfirst\n\nsecond\r\n"));
  QCOMPARE(output.count(), 2);
  QCOMPARE(output.at(0).first().toString(), QStringLiteral("first"));
  QCOMPARE(output.at(1).first().toString(), QStringLiteral("second"));

  core.setConnectionState(synergy::core::ConnectionState::Listening);
  QCOMPARE(connectionState.count(), 2);
  core.setConnectionState(synergy::core::ConnectionState::Listening);
  QCOMPARE(connectionState.count(), 2);
  core.setProcessState(synergy::core::ProcessState::Starting);
  QCOMPARE(processState.count(), 1);
  core.setProcessState(synergy::core::ProcessState::Starting);
  QCOMPARE(processState.count(), 1);
}

int main(int argc, char **argv)
{
  if (qgetenv("SYNERGY_R3_LOG_FRAMING_CHILD") == "1") {
    QCoreApplication child(argc, argv);
    const auto first = QByteArray("R3-") + QByteArray::fromHex("E4");
    std::fwrite(first.constData(), 1, static_cast<size_t>(first.size()), stdout);
    std::fflush(stdout);
    QThread::msleep(100);
    const auto remainder = QByteArray::fromHex("B8AD") + QStringLiteral("😀\nR3-TAIL").toUtf8();
    std::fwrite(remainder.constData(), 1, static_cast<size_t>(remainder.size()), stdout);
    std::fflush(stdout);
    const auto error = QStringLiteral("R3-ERR-中文\n").toUtf8();
    std::fwrite(error.constData(), 1, static_cast<size_t>(error.size()), stderr);
    std::fflush(stderr);
    return 7;
  }
  if (qgetenv("SYNERGY_R3_INERT_CORE_CHILD") == "1") {
    QCoreApplication child(argc, argv);
    const auto expectedSettings = QString::fromUtf8(QByteArray::fromHex(qgetenv("SYNERGY_R3_INERT_CORE_SETTINGS")));
    const auto arguments = child.arguments();
    const QStringList expectedArguments{
#ifdef Q_OS_WIN
        QString::fromLatin1(kWindowsCoreArgument),
#endif
        QStringLiteral("client"), QStringLiteral("--settings"), expectedSettings
    };
    if (expectedSettings.isEmpty() || arguments.size() != expectedArguments.size() + 1 ||
        !std::equal(expectedArguments.cbegin(), expectedArguments.cend(), arguments.cbegin() + 1))
      return 81;
    if (std::fgetc(stdin) != 'R')
      return 82;
    std::fputs("R3-INERT client settings-ok\n", stdout);
    std::fflush(stdout);
    // Only the parent controls lifetime; no core, IPC, GUI, input or clipboard is initialized.
    std::fgetc(stdin);
    return 0;
  }
  QTemporaryDir dir;
  if (!dir.isValid())
    return 1;
  const auto root = QFileInfo(dir.path()).canonicalFilePath();
  QString contextError;
  if (!synergy::runtime::configureIsolatedRuntime(
          {root, "tsr3-" + QUuid::createUuid().toString(QUuid::WithoutBraces)}, &contextError
      ))
    return 2;
  qputenv("XDG_CONFIG_HOME", root.toUtf8());
  qputenv("XDG_STATE_HOME", root.toUtf8());
  QApplication app(argc, argv);
  Settings::setSettingsFile(root + "/user/test.conf");
  Settings::setStateFile(root + "/state/app.state");
  Settings::setValue(Settings::Core::ComputerName, "Test-Server");
  R3SerializationTests tests;
  return QTest::qExec(&tests, argc, argv);
}
#include "R3SerializationTests.moc"
