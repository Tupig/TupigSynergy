/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016, 2025 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2012 Nick Bolton
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "DaemonApp.h"

#include "arch/Arch.h"
#include "base/EventQueue.h"
#include "base/Log.h"
#include "common/Constants.h"
#include "common/ExitCodes.h"
#include "common/IpcToken.h"
#include "common/Settings.h"
#ifdef Q_OS_WIN
#include "platform/win32/WindowsDataPaths.h"
#endif
#include "common/VersionInfo.h"
#include "ipc/DaemonIpcServer.h"

#if defined(Q_OS_WIN)
#include "arch/win32/ArchMiscWindows.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <wtsapi32.h>
#endif

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QThread>
#include <QTimer>

using namespace synergy::core;

static void handleError(const char *message = "Unrecognized error.");

#ifdef SYNERGY_UNIFIED_WINDOWS_MAIN
namespace synergy::windows {
int runService(int argc, char **argv)
#else
int main(int argc, char **argv)
#endif
{
#if defined(Q_OS_WIN)
  ArchMiscWindows::guardRuntimeVersion();

  // Save window instance for later use, e.g. `GetModuleFileName` which is used when installing the daemon.
  ArchMiscWindows::setInstanceWin32(GetModuleHandle(nullptr));
#endif

  Arch arch;
  arch.init();

  Log log;
  EventQueue events;

  // Daemon deliberately does not have a parent, as it will be moved to a new thread.
  DaemonApp daemon(events);

  QCoreApplication app(argc, argv);
  QCoreApplication::setApplicationName(QStringLiteral("%1 Daemon").arg(kAppName));
  // Same string core and the GUI print. Qt's --version on a Windows-subsystem
  // binary otherwise shows the four-part FILEVERSION resource (1.21.2.<tweak>).
  QCoreApplication::setApplicationVersion(QString::fromUtf8(kDisplayVersion));

  auto arguments = QCoreApplication::arguments();
#ifdef SYNERGY_UNIFIED_WINDOWS_MAIN
  arguments.removeAt(1);
#endif
  for (const auto &arg : arguments.mid(1)) {
    if (arg == QLatin1String("--version") || arg == QLatin1String("-v")) {
      // Match the version reported by the GUI and core roles.
      fputs(kDisplayVersion, stdout);
      fputc('\n', stdout);
      fflush(stdout);
      return s_exitSuccess;
    }
  }

  QCommandLineParser parser;
  parser.addHelpOption();
  parser.addVersionOption();

  const auto foregroundOption = QCommandLineOption({"f", "foreground"}, "Run in the foreground (show console)");
  parser.addOption(foregroundOption);

  parser.process(arguments);

#ifdef SYNERGY_UNIFIED_WINDOWS_MAIN
  if (Settings::isPortableMode()) {
    fputs("The portable application does not run the Windows service.\n", stderr);
    return s_exitArgs;
  }
#endif

  if (parser.isSet(foregroundOption)) {
    daemon.setForeground();
  }

  // Depends on whether foreground option was set.
#ifdef Q_OS_WIN
  Settings::setWindowsServiceMode();
#endif
  daemon.initLogging();

  // Important: Log the app name and version number to the log file daemon app has initialized
  // logging as it creates the file logger. Logging before would only log to stdout which is not
  // useful for troubleshooting Windows services.
  // It's important to write the version number to the log file so we can be certain the old daemon
  // was uninstalled, since sometimes Windows services can get stuck and fail to be removed.
  LOG_PRINT("%s v%s", qPrintable(QCoreApplication::applicationName()), kDisplayVersion);
  LOG_INFO("settings file: %s", qPrintable(Settings::settingsFile()));

  // Default log level to system setting (found in Registry).
  auto logLevel = Settings::value(Settings::Daemon::LogLevel).toString().toStdString();
  if (!logLevel.empty()) {
    CLOG->setFilter(logLevel.c_str());
    LOG_DEBUG("log level: %s", logLevel.c_str());
  }

  try {

#if defined(Q_OS_WIN)
    // Show warning if not running as admin as daemon will behave differently.
    if (!ArchMiscWindows::isProcessElevated()) {
      LOG_WARN(QT_TRANSLATE_NOOP("EngineLogMessages", "not running as admin, some features may not work"));
    }
#endif

    const auto ipcServer = new ipc::DaemonIpcServer(&app, DaemonApp::logFilename()); // NOSONAR - Qt managed
    if (!ipcServer->listen()) {
      handleError("ipc server failed to listen");
      return s_exitFailed;
    }
    if (Settings::isWindowsInstalledLayout() &&
        !synergy::restrictSystemDirectoryPermissions(Settings::windowsServiceInputDirectory(), false)) {
      handleError("cannot secure the Windows service input directory");
      return s_exitFailed;
    }
    daemon.connectIpcServer(ipcServer);

    // Token files may be created before anyone is logged on. Only SYSTEM can
    // see the console user, so refresh access on logon, logout, and user
    // switches, including logon inside an already active session.
    QTimer tokenAccessTimer;
    QObject::connect(&tokenAccessTimer, &QTimer::timeout, &app, [previousSid = std::wstring{}]() mutable {
      const auto sid = synergy::platform::windowsConsoleUserSid();
      if (sid == previousSid) {
        return;
      }
      previousSid = sid;
      if (Settings::isWindowsInstalledLayout()) {
        synergy::restrictSystemDirectoryPermissions(Settings::settingsPath());
        synergy::restrictSystemDirectoryPermissions(Settings::windowsServiceInputDirectory(), false);
      }
      synergy::refreshIpcTokenAccess(QString::fromLatin1(kDaemonIpcName));
      synergy::refreshIpcTokenAccess(QString::fromLatin1(kCoreIpcName));
    });
    tokenAccessTimer.start(1000);

    QThread daemonThread;
    QObject::connect(&daemonThread, &QThread::finished, &app, &QCoreApplication::quit);
    daemon.run(daemonThread);

    const auto exitCode = QCoreApplication::exec();
    daemonThread.wait();

    LOG_DEBUG("daemon exited, code: %d", exitCode);
    return exitCode;

  } catch (std::exception &e) {
    handleError(e.what());
    return s_exitFailed;
  } catch (...) {
    handleError();
    return s_exitFailed;
  }
}

#ifdef SYNERGY_UNIFIED_WINDOWS_MAIN
} // namespace synergy::windows
#elif defined(Q_OS_WIN)
// Win32 subsystem entry point (simply forwards to main).
// We need this because using regular main under the Win32 subsystem results in empty args.
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
  return main(__argc, __argv);
}

#endif

static void handleError(const char *message)
{
  // Always print error to stdout in case run as CLI program.
  LOG_ERR("%s", message);

#if defined(Q_OS_WIN)
  // Show a message box for when run from MSI in Win32 subsystem.
  const std::string title = std::string(kAppName) + " daemon error";
  MessageBoxA(nullptr, message, title.c_str(), MB_OK | MB_ICONERROR);
#endif
}
