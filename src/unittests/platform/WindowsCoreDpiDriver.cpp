/* SPDX-License-Identifier: MIT */

#include "base/FinalAction.h"
#include "common/Constants.h"
#include "common/Settings.h"
#include "gui/FileTail.h"
#include "gui/config/ServerConfig.h"
#include "gui/core/CoreProcess.h"
#include "gui/ipc/CoreIpcClient.h"
#include "gui/ipc/DaemonIpcClient.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QProcess>
#include <QSettings>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>

#include <cstdio>
#include <memory>
#include <string>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

using synergy::core::ConnectionState;
using synergy::core::ProcessState;
using synergy::gui::CoreProcess;
using synergy::gui::ipc::CoreIpcClient;
using synergy::gui::ipc::DaemonIpcClient;

int fail(const char *phase)
{
  std::fprintf(stderr, "FAILED %s\n", phase);
  return 1;
}

template <class Ready> bool waitUntil(Ready ready, int timeout = 20000)
{
  QElapsedTimer timer;
  timer.start();
  while (!ready() && timer.elapsed() < timeout) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QThread::msleep(20);
  }
  return ready();
}

struct CoreLog
{
  bool started = false;
  bool dpiWarning = false;

  void observe(const QString &line)
  {
    started |= line.contains(QStringLiteral("server started successfully, waiting for clients"), Qt::CaseInsensitive);
    dpiWarning |= line.contains(QStringLiteral("SetProcessDpiAwarenessContext() failed"), Qt::CaseInsensitive);
  }
};

struct StagedInput
{
  QString path;
  QString source;
  QByteArray digest;
};

QByteArray fileDigest(const QString &path)
{
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  return file.open(QIODevice::ReadOnly) && hash.addData(&file) ? hash.result() : QByteArray{};
}

bool removeStagedInput(const StagedInput &input)
{
#ifdef Q_OS_WIN
  const QFileInfo file(input.path);
  if (file.isSymLink() || file.isJunction()) {
    return false;
  }
  const auto native = QDir::toNativeSeparators(file.absoluteFilePath()).toStdWString();
  const auto handle = CreateFileW(
      native.c_str(), DELETE | GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT,
      nullptr
  );
  if (handle == INVALID_HANDLE_VALUE) {
    return GetLastError() == ERROR_FILE_NOT_FOUND;
  }
  const auto close = synergy::finally([&] { CloseHandle(handle); });
  BY_HANDLE_FILE_INFORMATION info{};
  std::wstring canonical(32768, L'\0');
  const DWORD length = GetFinalPathNameByHandleW(handle, canonical.data(), static_cast<DWORD>(canonical.size()), 0);
  if (!GetFileInformationByHandle(handle, &info) || info.nNumberOfLinks != 1 ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 || length <= 4 ||
      length >= canonical.size() || canonical.compare(0, 4, L"\\\\?\\") != 0 ||
      CompareStringOrdinal(native.c_str(), -1, canonical.c_str() + 4, -1, TRUE) != CSTR_EQUAL) {
    return false;
  }
  QCryptographicHash hash(QCryptographicHash::Sha256);
  char buffer[4096];
  DWORD count = 0;
  do {
    if (!ReadFile(handle, buffer, sizeof(buffer), &count, nullptr)) {
      return false;
    }
    hash.addData(QByteArrayView(buffer, count));
  } while (count != 0);
  FILE_DISPOSITION_INFO remove{TRUE};
  return hash.result() == input.digest &&
         SetFileInformationByHandle(handle, FileDispositionInfo, &remove, sizeof(remove));
#else
  Q_UNUSED(input);
  return false;
#endif
}

quint32 idleDaemon(const QString &observer, quint16 port, const QString &image)
{
  QProcess check;
  check.start(
      observer, {QStringLiteral("--disposable"), QStringLiteral("--service-idle"), QString::number(port), image}
  );
  if (!check.waitForFinished(2000) || check.exitStatus() != QProcess::NormalExit || check.exitCode() != 0) {
    return 0;
  }
  return check.readAllStandardOutput().trimmed().toUInt();
}

bool stageFixture(const QString &settingsPath, const QString &layoutPath, quint16 port, bool service)
{
  QFile layout(layoutPath);
  const QByteArray content = "section: screens\n\tDpiProbe:\nend\nsection: options\n\tclipboardSharing = false\nend\n";
  if (!layout.open(QIODevice::WriteOnly | QIODevice::NewOnly) || layout.write(content) != content.size()) {
    return false;
  }
  layout.close();

  QSettings config(settingsPath, QSettings::IniFormat);
  config.setValue(Settings::Core::ComputerName, QStringLiteral("DpiProbe"));
  config.setValue(Settings::Core::CoreMode, int(Settings::Server));
  config.setValue(Settings::Core::Interface, QStringLiteral("127.0.0.1"));
  config.setValue(Settings::Core::Port, port);
  config.setValue(Settings::Core::ProcessMode, int(service ? Settings::Service : Settings::Desktop));
  config.setValue(Settings::Core::Language, QStringLiteral("en"));
  config.setValue(Settings::Core::UseHooks, false);
  config.setValue(Settings::Core::PreventSleep, false);
  config.setValue(Settings::Core::EnableEnterCommand, false);
  config.setValue(Settings::Core::EnableExitCommand, false);
  config.setValue(Settings::Security::TlsEnabled, false);
  config.setValue(Settings::FileTransfer::Enabled, false);
  config.setValue(Settings::Server::ExternalConfig, true);
  config.setValue(Settings::Server::ExternalConfigFile, layoutPath);
  config.setValue(Settings::Log::ToFile, false);
  config.sync();
  return config.status() == QSettings::NoError;
}

} // namespace

int main(int argc, char **argv)
{
  // Keep production in-process diagnostics out of the redacted fixture record.
  qInstallMessageHandler([](QtMsgType, const QMessageLogContext &, const QString &) {});
  QApplication app(argc, argv);
  const auto args = app.arguments();
  if (args.size() != 4 || args[1] != QStringLiteral("--disposable") ||
      (args[2] != QStringLiteral("desktop") && args[2] != QStringLiteral("service")) ||
      QApplication::platformName() != QStringLiteral("windows")) {
    return fail("arguments-or-platform");
  }

  const bool service = args[2] == QStringLiteral("service");
  const auto mode = service ? Settings::Service : Settings::Desktop;
  const QDir bin(QCoreApplication::applicationDirPath());
  const QFileInfo standalone(bin.filePath(QString::fromLatin1(kCoreBinName)));
  const auto image =
      (standalone.isFile() ? standalone : QFileInfo(bin.filePath(QStringLiteral("synergy.exe")))).canonicalFilePath();
  const auto observer = bin.filePath(QStringLiteral("WindowsCoreDpiProbe.exe"));
  const QFileInfo marker(bin.filePath(QStringLiteral("synergy.install")));
  const bool installed =
      bin.dirName().compare(QStringLiteral("bin"), Qt::CaseInsensitive) == 0 && marker.isFile() && !marker.isSymLink();
  const QFileInfo portableMarker(bin.filePath(QStringLiteral("settings/synergy.portable")));
  const bool portable = portableMarker.isFile() && !portableMarker.isSymLink();
  if (image.isEmpty() || !QFileInfo(observer).isFile() || (!installed && (service || !portable)) ||
      QFileInfo(image).canonicalPath().compare(bin.canonicalPath(), Qt::CaseInsensitive) != 0) {
    return fail("package-layout");
  }
  QFile executable(image);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!executable.open(QIODevice::ReadOnly) || !hash.addData(&executable) ||
      QString::fromLatin1(hash.result().toHex()) != args[3]) {
    return fail("package-hash");
  }
  executable.close();

  QLocalSocket existingCore;
  existingCore.connectToServer(QString::fromLatin1(kCoreIpcName));
  if (existingCore.waitForConnected(500) || existingCore.error() != QLocalSocket::ServerNotFoundError) {
    return fail("core-endpoint-preflight");
  }

  QTcpServer reservation;
  if (!reservation.listen(QHostAddress::LocalHost, 0)) {
    return fail("loopback-fixture");
  }
  const auto port = reservation.serverPort();

  QTemporaryDir fixture;
  const auto fixtureName = QStringLiteral("dpi-probe-%1.conf").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
  const auto settingsPath = fixture.filePath(fixtureName);
  if (!fixture.isValid() ||
      !stageFixture(settingsPath, fixture.filePath(QStringLiteral("server.conf")), port, service)) {
    return fail("fixture-settings");
  }
  // Read the production system root before overriding the settings file.
  // Legacy CoreProcess copies the fixture basename; the unified build stages
  // fixed service inputs under the MSI's protected user/shared directory.
  QList<StagedInput> staged;
  if (service) {
    const QDir shared(Settings::systemDir());
    const QDir privateInput(shared.filePath(QStringLiteral("service-input")));
    const bool unified = QFileInfo(image).fileName() == QStringLiteral("synergy.exe");
    const auto expectedRoot = unified
                                  ? bin.filePath(QStringLiteral("../user/shared"))
                                  : QDir(qEnvironmentVariable("ProgramData")).filePath(QString::fromLatin1(kAppName));
    if (shared.canonicalPath().isEmpty() ||
        shared.canonicalPath().compare(shared.absolutePath(), Qt::CaseInsensitive) != 0 ||
        shared.canonicalPath().compare(QFileInfo(expectedRoot).canonicalFilePath(), Qt::CaseInsensitive) != 0 ||
        (unified && (privateInput.canonicalPath().isEmpty() ||
                     privateInput.canonicalPath().compare(privateInput.absolutePath(), Qt::CaseInsensitive) != 0))) {
      return fail("service-input-root");
    }
    staged = unified ? QList<StagedInput>{{privateInput.filePath(QStringLiteral("core.conf")), settingsPath, {}},
                                          {privateInput.filePath(QStringLiteral("server.conf")),
                                           fixture.filePath(QStringLiteral("server.conf")), {}}}
                     : QList<StagedInput>{{shared.filePath(fixtureName), settingsPath, {}}};
    for (const auto &file : staged) {
      const QFileInfo existing(file.path);
      if (existing.exists() || existing.isSymLink() || existing.isJunction()) {
        return fail("preexisting-service-input");
      }
    }
  }
  Settings::setSettingsFile(settingsPath);
  Settings::setStateFile(fixture.filePath(QStringLiteral("state.ini")));
  Settings::save(false);
  for (auto &file : staged) {
    file.digest = fileDigest(file.source);
    if (file.digest.isEmpty()) {
      return fail("service-input-digest");
    }
  }

  CoreLog coreLog;
  DaemonIpcClient daemon;
  std::unique_ptr<synergy::gui::FileTail> serviceLog;
  QString reportedLogPath;
  if (service) {
    const auto logs = QFileInfo(bin.filePath(QStringLiteral("../logs/service"))).canonicalFilePath();
    QObject::connect(&daemon, &DaemonIpcClient::connected, &daemon, &DaemonIpcClient::requestLogPath);
    QObject::connect(&daemon, &DaemonIpcClient::logPathReceived, &app, [&](const QString &value) {
      reportedLogPath = QFileInfo(value).canonicalFilePath();
    });
    daemon.connectToServer();
    if (!waitUntil([&] { return daemon.isConnected() && !reportedLogPath.isEmpty(); }) || logs.isEmpty() ||
        (reportedLogPath.compare(logs, Qt::CaseInsensitive) != 0 &&
         QFileInfo(reportedLogPath).canonicalPath().compare(logs, Qt::CaseInsensitive) != 0)) {
      return fail("authenticated-service-log");
    }
    serviceLog = std::make_unique<synergy::gui::FileTail>(reportedLogPath);
    QObject::connect(serviceLog.get(), &synergy::gui::FileTail::newLine, &app, [&](const QString &line) {
      coreLog.observe(line);
    });
  }

  const synergy::gui::ServerConfig config;
  CoreProcess core(config);
  bool requestedStop = false;
  bool ended = false;
  bool failed = false;
  QObject::connect(&core, &CoreProcess::error, &app, [&](auto) { failed = true; });
  QObject::connect(&core, &CoreProcess::processStateChanged, &app, [&](ProcessState state) {
    if (!service && requestedStop && state == ProcessState::RetryPending) {
      QMetaObject::invokeMethod(&core, [&] { core.stop(mode); }, Qt::QueuedConnection);
    }
  });
  if (!service) {
    QObject::connect(&core, &CoreProcess::logLine, &app, [&](const QString &line) { coreLog.observe(line); });
  }
  reservation.close();
  const auto daemonPid = service ? idleDaemon(observer, port, image) : 0;
  if (service && !daemonPid) {
    return fail("service-baseline-idle");
  }
  const auto cleanupServiceInputs = [&] {
    if (!service) {
      return true;
    }
    if (!waitUntil([&] { return idleDaemon(observer, port, image) == daemonPid; }, 7000)) {
      return false;
    }
    bool removed = true;
    for (const auto &file : staged) {
      removed &= removeStagedInput(file);
    }
    return removed;
  };
  const auto cleanup = synergy::finally([&] {
    if (ended) {
      return;
    }
    if (core.processState() != ProcessState::Stopped) {
      if (core.processState() != ProcessState::Stopping) {
        core.stop(mode);
      }
      if (!waitUntil([&] { return core.processState() == ProcessState::Stopped; }, 5000)) {
        if (service) {
          fixture.setAutoRemove(false);
          fail("service-stop-unconfirmed-inputs-retained");
        }
        return;
      }
    }
    if (!cleanupServiceInputs()) {
      fixture.setAutoRemove(false);
      fail("service-input-cleanup-unconfirmed");
    }
  });

  core.setMode(Settings::Server);
  core.start(mode);
  if (!waitUntil([&] {
        return failed || (core.processState() == ProcessState::Started &&
                          core.connectionState() == ConnectionState::Listening && coreLog.started);
      }) ||
      failed) {
    return fail("authenticated-core-start");
  }

  CoreIpcClient desktop;
  bool desktopStopAccepted = false;
  if (!service) {
    QObject::connect(&desktop, &CoreIpcClient::serverShutdown, &app, [&] { desktopStopAccepted = true; });
    desktop.connectToServer();
    if (!waitUntil([&] { return desktop.isConnected(); })) {
      return fail("authenticated-desktop-stop-client");
    }
  }

  QProcess process;
  process.start(
      observer, {QStringLiteral("--disposable"), args[2], QStringLiteral("0"),
                 service ? QStringLiteral("0") : QString::number(QCoreApplication::applicationPid()),
                 QString::number(port), image}
  );
  if (!process.waitForStarted(5000) ||
      !waitUntil([&] { return process.canReadLine() || process.state() == QProcess::NotRunning; }, 5000) ||
      process.readLine().trimmed() != "READY") {
    return fail("native-observer-ready");
  }

  requestedStop = true;
  if (service) {
    core.stop(mode);
  } else {
    desktop.sendStop();
    desktop.flushPendingWrites();
  }
  if (!waitUntil(
          [&] {
            return process.state() == QProcess::NotRunning && core.processState() == ProcessState::Stopped &&
                   (service || desktopStopAccepted);
          },
          32000
      ) ||
      process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    return fail("correlated-core-stop");
  }
  ended = true;
  if (!cleanupServiceInputs()) {
    fixture.setAutoRemove(false);
    return fail("service-fixture-cleanup");
  }

  const auto observed = QJsonDocument::fromJson(process.readAllStandardOutput());
  if (!observed.isObject() || observed.object().value(QStringLiteral("image_sha256")).toString() != args[3] ||
      !coreLog.started || coreLog.dpiWarning) {
    return fail("runtime-evidence");
  }
  QJsonObject evidence{
      {"probe", observed.object()}, {"authenticated_start", true}, {"authenticated_stop", true},
      {"startup_seen", true},       {"dpi_warning", false},
  };
  if (service) {
    evidence.insert(QStringLiteral("service_launch_id_matched"), true);
  }
  const QJsonObject response{{"role", args[2]}, {"evidence", evidence}};
  std::puts(QJsonDocument(response).toJson(QJsonDocument::Compact).constData());
  return 0;
}
