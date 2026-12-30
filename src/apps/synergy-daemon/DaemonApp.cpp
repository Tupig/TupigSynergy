/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-FileCopyrightText: (C) 2012 - 2025 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "DaemonApp.h"

#include "arch/Arch.h"
#include "base/IEventQueue.h"
#include "base/Log.h"
#include "base/LogOutputters.h"
#include "common/ExitCodes.h"
#include "common/RelativePath.h"
#include "common/RuntimeLogPaths.h"
#include "common/Settings.h"
#include "ipc/DaemonIpcServer.h"

#if defined(Q_OS_WIN)
#include "MSWindowsDebugOutputter.h"
#include "MSWindowsEventQueueBuffer.h"
#include "MSWindowsWatchdog.h"
#include "Screen.h"
#include "arch/win32/ArchDaemonWindows.h"
#include "platform/win32/WindowsDataPaths.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#endif

#include <QCoreApplication>
#include <QFileInfo>
#include <QMetaObject>
#include <QSettings>
#include <QUuid>

using namespace synergy::core;

DaemonApp::DaemonApp(IEventQueue &events) : m_events(events)
{
  // do nothing
}

DaemonApp::~DaemonApp() = default;

void DaemonApp::saveLogLevel(const QString &logLevel) const
{
  LOG_DEBUG("log level changed: %s", logLevel.toUtf8().constData());
  CLOG->setFilter(logLevel.toUtf8().constData());
  Settings::setValue(Settings::Daemon::LogLevel, logLevel);
}

void DaemonApp::setConfigFile(const QString &configFile)
{
#ifdef Q_OS_WIN
  if (Settings::isWindowsInstalledLayout() &&
      configFile != synergy::relativeToDirectory(Settings::settingsPath(), Settings::windowsServiceConfigFile())) {
    LOG_ERR("refusing to load a non-managed service configuration");
    m_configFile.clear();
    return;
  }
#endif
  if (!synergy::isSafeRelativePath(configFile)) {
    LOG_ERR("config file must be a relative path under the settings directory: %s", qPrintable(configFile));
    m_configFile.clear();
    return;
  }

  LOG_DEBUG("config file updated: %s", configFile.toUtf8().constData());
  m_configFile = configFile;
}

void DaemonApp::applyWatchdogCommand(const QString &launchId)
{
#if defined(Q_OS_WIN)
  if (Settings::isWindowsInstalledLayout() && launchId.isEmpty()) {
    LOG_ERR("cannot apply watchdog command: no launch identifier");
    return;
  }
  if (m_configFile.isEmpty()) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "cannot apply watchdog command: no config file set"));
    return;
  }

  // Only a relative path is accepted. It is joined to the settings directory here,
  // so an IPC caller cannot name a drive, a UNC share, or a parent directory.
  const auto configPath = synergy::resolveRelativePath(Settings::settingsPath(), m_configFile);
  if (configPath.isEmpty()) {
    LOG_ERR("cannot apply watchdog command: config file must be a relative path: %s", qPrintable(m_configFile));
    return;
  }
  std::unique_ptr<synergy::platform::WindowsServiceInputPin> pinnedInput;
  if (Settings::isWindowsInstalledLayout()) {
    if (configPath == Settings::windowsServiceConfigFile())
      pinnedInput = std::make_unique<synergy::platform::WindowsServiceInputPin>(configPath);
    if (!pinnedInput || !pinnedInput->isValid()) {
      LOG_ERR("refusing to load a non-managed service configuration");
      return;
    }
  }

  if (!synergy::canonicalFileIsInsideDirectory(Settings::settingsPath(), configPath)) {
    LOG_ERR(
        "cannot apply watchdog command: config file must stay inside the settings directory: %s", qPrintable(configPath)
    );
    return;
  }

  QSettings config(configPath, QSettings::IniFormat);
  const auto coreMode = config.value(Settings::Core::CoreMode).toInt();
  const auto elevate = config.value(Settings::Daemon::Elevate, !Settings::isPortableMode()).toBool();

  QString modeArg;
  if (coreMode == Settings::CoreMode::Server) {
    modeArg = QStringLiteral("server");
  } else if (coreMode == Settings::CoreMode::Client) {
    modeArg = QStringLiteral("client");
  } else {
    LOG_ERR("cannot apply watchdog command: invalid core mode in config: %d", coreMode);
    return;
  }

#ifdef SYNERGY_UNIFIED_WINDOWS_MAIN
  const auto corePath = QCoreApplication::applicationFilePath();
  modeArg.prepend(QString::fromLatin1(kWindowsCoreArgument) + QLatin1Char(' '));
#else
  const auto corePath = QStringLiteral("%1/%2").arg(QCoreApplication::applicationDirPath(), kCoreBinName);
#endif
  auto command = QStringLiteral("\"%1\" %2 --settings \"%3\"").arg(corePath, modeArg, configPath);
  if (!launchId.isEmpty())
    command += QStringLiteral(" --service-launch-id ") + launchId;

  LOG_DEBUG("applying watchdog command (elevate: %s)", elevate ? "yes" : "no");
  m_launchId = launchId;
  // Preserve the correlation across service restarts. Bind the identifier to
  // this config so an older build changing the path cannot reuse the record.
  Settings::setValue(Settings::Daemon::ConfigFile, m_configFile);
  Settings::setValue(
      Settings::Daemon::Launch, launchId.isEmpty() ? QVariant() : QVariant(launchId + ' ' + m_configFile)
  );
  Settings::save(false);
  m_watchdog->setProcessConfig(command.toStdString(), elevate);
#else
  Q_UNUSED(launchId)
  LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "applying watchdog command not implemented on this platform"));
#endif
}

void DaemonApp::clearWatchdogCommand(const QString &launchId)
{
  // A delayed GUI cancellation must not clear a newer accepted request.
  if (!launchId.isEmpty() && launchId != m_launchId)
    return;

  LOG_DEBUG("clearing watchdog command");

  // Clear the persisted config path so the daemon does not auto-start the core on next boot.
  m_configFile.clear();
  m_launchId.clear();
  Settings::setValue(Settings::Daemon::ConfigFile);
  Settings::setValue(Settings::Daemon::Launch);
  Settings::save(false);

#if defined(Q_OS_WIN)
  m_watchdog->setProcessConfig("", false);
#else
  LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "clearing watchdog command not implemented on this platform"));
#endif
}

void DaemonApp::clearSettings()
{
  LOG_INFO(QT_TRANSLATE_NOOP("EngineLogMessages", "clearing daemon settings"));
  m_configFile.clear();
  Settings::setValue(Settings::Daemon::ConfigFile);
  Settings::setValue(Settings::Daemon::Launch);
  Settings::setValue(Settings::Daemon::LogFile);
  Settings::setValue(Settings::Daemon::LogLevel);
}

void DaemonApp::connectIpcServer(ipc::DaemonIpcServer *ipcServer)
{
  // Use direct connection as this object is on it's own thread,
  // and so is on a different event loop to the main Qt loop.
  connect(ipcServer, &ipc::DaemonIpcServer::logLevelChanged, this, &DaemonApp::saveLogLevel, Qt::DirectConnection);
  connect(ipcServer, &ipc::DaemonIpcServer::configFileChanged, this, &DaemonApp::setConfigFile, Qt::DirectConnection);
  connect(
      ipcServer, &ipc::DaemonIpcServer::startRequested, this, &DaemonApp::applyWatchdogCommand, Qt::DirectConnection
  );
  connect(
      ipcServer, &ipc::DaemonIpcServer::stopRequested, this, &DaemonApp::clearWatchdogCommand, Qt::DirectConnection
  );
  connect(
      ipcServer, &ipc::DaemonIpcServer::clearSettingsRequested, this, &DaemonApp::clearSettings, Qt::DirectConnection
  );
  m_ipcServer = ipcServer;
}

#if defined(Q_OS_WIN)
void DaemonApp::forwardStartFailure(const std::string &reason)
{
  auto *server = m_ipcServer;
  if (server == nullptr) {
    LOG_WARN("daemon start failed before the ipc server was connected, not reporting");
    return;
  }

  // 只有当前这次启动的失败才值得回推。请求被取消后迟到的失败已经过期，
  // 界面按标识对不上就会忽略它。
  const auto launchId = m_launchId;
  if (launchId.isEmpty()) {
    LOG_WARN("daemon start failed without a pending launch, not reporting");
    return;
  }

  const auto detail = QString::fromStdString(reason);
  QMetaObject::invokeMethod(
      server, [server, launchId, detail] { server->reportStartFailure(launchId, detail); }, Qt::QueuedConnection
  );
}
#endif

void DaemonApp::run(QThread &daemonThread)
{
  LOG_INFO(QT_TRANSLATE_NOOP("EngineLogMessages", "starting daemon"));

  // Important: Move the daemon app to the daemon thread before creating any more Qt objects
  // owned by the daemon app, as they will be created on the daemon thread.
  moveToThread(&daemonThread);

  connect(&daemonThread, &QThread::started, this, [this, &daemonThread]() {
    LOG_DEBUG("daemon thread started");

    if (m_foreground) {
      LOG_DEBUG("running daemon in foreground");
      mainLoop();
    } else {
      LOG_DEBUG("running daemon in background (daemonizing)");
      ARCH->daemonize([this] { return daemonLoop(); });
    }

    daemonThread.quit();
    LOG_DEBUG("daemon thread finished");
  });

#if defined(Q_OS_WIN)
  m_watchdog = std::make_unique<MSWindowsWatchdog>(m_foreground, *m_fileLogOutputter);
  // 失败回调在 watchdog 的主循环线程上跑，而套接字归 IPC 服务的主线程所有，
  // 所以这里排队投递，别在线程里直接写套接字。
  m_watchdog->setStartFailureCallback([this](const std::string &reason) { forwardStartFailure(reason); });

  if (const auto persistedConfig = Settings::value(Settings::Daemon::ConfigFile).toString();
      !persistedConfig.isEmpty()) {
    auto relativeConfig = persistedConfig;
    if (!synergy::isSafeRelativePath(relativeConfig)) {
      relativeConfig = synergy::relativeToDirectory(Settings::settingsPath(), persistedConfig);
    }
    if (!synergy::isSafeRelativePath(relativeConfig)) {
      LOG_ERR("ignoring stored config path that is not relative: %s", qPrintable(persistedConfig));
      Settings::setValue(Settings::Daemon::ConfigFile);
      Settings::setValue(Settings::Daemon::Launch);
    } else {
      LOG_DEBUG("using last known config file: %s", qPrintable(relativeConfig));
      m_configFile = relativeConfig;
      const auto launch = Settings::value(Settings::Daemon::Launch).toString();
      const auto separator = launch.indexOf(QLatin1Char(' '));
      const auto launchId =
          separator > 0 && launch.mid(separator + 1) == relativeConfig ? QUuid(launch.left(separator)) : QUuid();
      applyWatchdogCommand(launchId.isNull() ? QString() : launchId.toString(QUuid::WithoutBraces));
    }
  }
#endif

  LOG_DEBUG("starting daemon thread");
  daemonThread.start();
}

int DaemonApp::daemonLoop()
{
#if defined(Q_OS_WIN)
  // Runs the daemon through the Windows service controller, which controls the program lifecycle.
  return ArchDaemonWindows::runDaemon([this]() { return mainLoop(); });
#else
  return mainLoop();
#endif
}

int DaemonApp::mainLoop()
{
#if defined(Q_OS_WIN)
  if (m_watchdog == nullptr) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "watchdog not initialized"));
    return s_exitFailed;
  }
  ArchDaemonWindows::daemonRunning(true);
#endif

  try {
#if defined(Q_OS_WIN)
    // Install the platform event queue to handle service stop events.
    // This must be done on the same thread as the event loop, otherwise the service stop
    // request will not add the quit event to the event queue, and the service won't stop.
    m_events.adoptBuffer(new MSWindowsEventQueueBuffer(&m_events));

    LOG_DEBUG("starting watchdog threads");
    m_watchdog->startAsync();
#endif

    LOG_INFO(QT_TRANSLATE_NOOP("EngineLogMessages", "daemon is running"));
    m_events.loop();
  } catch (std::exception &e) { // NOSONAR - Catching all exceptions
    LOG_CRIT("daemon error: %s", e.what());
  } catch (...) { // NOSONAR - Catching remaining exceptions
    LOG_CRIT(QT_TRANSLATE_NOOP("EngineLogMessages", "daemon unknown error"));
  }

  LOG_INFO(QT_TRANSLATE_NOOP("EngineLogMessages", "daemon is stopping"));

#if defined(Q_OS_WIN)
  try {
    LOG_DEBUG("stopping process watchdog");
    m_watchdog->stop();
  } catch (std::exception &e) { // NOSONAR - Catching all exceptions
    LOG_CRIT("daemon stop watchdog error: %s", e.what());
  } catch (...) { // NOSONAR - Catching remaining exceptions
    LOG_CRIT(QT_TRANSLATE_NOOP("EngineLogMessages", "daemon stop watchdog unknown error"));
  }
  ArchDaemonWindows::daemonRunning(false);
#endif

  return s_exitSuccess;
}

QString DaemonApp::logFilename()
{
  if (synergy::usesManagedRuntimeLogs()) {
    return synergy::managedRuntimeLogDirectory(synergy::RuntimeLogRole::Daemon);
  }
  return Settings::value(Settings::Daemon::LogFile).toString();
}

void DaemonApp::setForeground()
{
  m_foreground = true;
  showConsole();
}

void DaemonApp::initLogging()
{
#if defined(Q_OS_WIN)
  if (!m_foreground) {
    // Only use MS debug outputter when the process is daemonized, since stdout won't be accessible
    // in that case, but is accessible when running in the foreground.
    CLOG->insert(new MSWindowsDebugOutputter()); // NOSONAR - Adopted by `Log`
  }
#endif

  const auto file = logFilename();
  if (file.isEmpty()) {
    LOG_WARN(QT_TRANSLATE_NOOP("EngineLogMessages", "could not prepare the service log directory"));
  }

  m_fileLogOutputter = new FileLogOutputter(
      file, synergy::usesManagedRuntimeLogs() ? FileLogOutputter::Mode::SegmentedDirectory
                                              : FileLogOutputter::Mode::SingleFile
  ); // NOSONAR - Adopted by `Log`
  CLOG->insert(m_fileLogOutputter, true);
}

void DaemonApp::showConsole()
{
#if defined(Q_OS_WIN)
  // The daemon bin is compiled using the Win32 subsystem which works best for Windows services,
  // so when running as a foreground process we need to allocate a console (or we won't see output).
  // It is important to do this inside the arg check loop so that we can attach console ahead
  // of log output generated by handling other args.
  AllocConsole();
  freopen("CONOUT$", "w", stdout);
  freopen("CONOUT$", "w", stderr);
#endif
}
