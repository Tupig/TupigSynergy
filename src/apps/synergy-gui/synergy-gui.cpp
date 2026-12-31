/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2024 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-FileCopyrightText: (C) 2012 - 2024 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2008 Volker Lanz <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "common/Constants.h"
#include "common/ExitCodes.h"
#include "common/I18N.h"
#include "common/PlatformInfo.h"
#include "common/RuntimeContext.h"
#include "common/UrlConstants.h"
#include "common/VersionInfo.h"
#include "gui/AppStyle.h"
#include "gui/Diagnostic.h"
#include "gui/MainWindow.h"
#include "gui/Messages.h"
#include "gui/StyleUtils.h"

#ifdef SYNERGY_STARTUP_PROBE
#include "R3StartupProbeBootstrap.h"
#endif

#ifdef SYNERGY_EXTRA_HEADER
#include "app/hooks/gui_hook.h"
#endif

#include <QApplication>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDebug>
#include <QDesktopServices>
#if !defined(Q_OS_MACOS)
#include <QLocalSocket>
#include <QSharedMemory>
#endif
#include <QMessageBox>
#include <QPushButton>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#if defined(Q_OS_MACOS)
#include "platform/macos/InstanceGuard.h"
#include "platform/macos/OSXSDKHeaders.h"
#include <cstdlib>
#endif

#if defined(Q_OS_UNIX) && defined(QT_DEBUG)
#include <QLoggingCategory>
#endif

#if !defined(Q_OS_MAC) && !defined(Q_OS_WIN)
#include "XDGPortalRegistry.h"
#endif

#ifdef SYNERGY_UNIFIED_WINDOWS_MAIN
#include <string_view>

namespace synergy::windows {
int runCore(int argc, char **argv);
int runService(int argc, char **argv);
} // namespace synergy::windows
#endif

using namespace synergy::gui;

const static auto kHeader = QStringLiteral("%1: %2\n").arg(kAppName, kDisplayVersion);

static int runGui(int argc, char *argv[])
{
#if defined(Q_OS_UNIX) && defined(QT_DEBUG)
  // Fixes Fedora bug where qDebug() messages aren't printed.
  QLoggingCategory::setFilterRules(QStringLiteral("*.debug=true\nqt.*=false"));
#endif

#if !defined(Q_OS_MAC) && !defined(Q_OS_WIN)
  synergy::platform::setAppId();
#endif

  QCoreApplication::setApplicationName(kAppName);
  QCoreApplication::setOrganizationName(kAppName);
  QCoreApplication::setApplicationVersion(kVersion);
  QCoreApplication::setOrganizationDomain(kOrgDomain); // used in prefix, can't be a url
  QGuiApplication::setDesktopFileName(kRevFqdnName);

#ifdef SYNERGY_STARTUP_PROBE
  QStringList probeArguments;
  for (int index = 0; index < argc; ++index)
    probeArguments.append(QString::fromLocal8Bit(argv[index]));
  if (!synergy::testing::configureStartupProbe(probeArguments))
    return s_exitFailed;
#endif

  QApplication app(argc, argv);
#ifdef SYNERGY_STARTUP_PROBE
  synergy::testing::startupProbeApplicationReady(&app);
  synergy::testing::startupProbePhase("application-ready");
#endif
  {
    // 设计稿以 13px 为基准字号；Qt 默认按点值放大，这里统一成像素。
    auto font = app.font();
    font.setPixelSize(13);
    app.setFont(font);
  }
  app.setStyleSheet(synergy::gui::appStyleSheet());
  synergy::gui::installButtonFeedback();
#ifdef SYNERGY_STARTUP_PROBE
  synergy::testing::startupProbePhase("style-ready");
#endif

#ifdef SYNERGY_EXTRA_HEADER
  synergy::hooks::onPreInit();
#endif
#ifdef SYNERGY_STARTUP_PROBE
  synergy::testing::startupProbePhase("preinit-ready");
  if (!synergy::testing::afterStartupProbePreInit())
    return s_exitFailed;
#endif

  // Ensure the I18N object is made before strings
  const auto initialLanguage = I18N::currentLanguage();
  QTextStream(stdout) << QCoreApplication::translate("EngineLogMessages", "initial language: ") << initialLanguage
                      << '\n';
#ifdef SYNERGY_STARTUP_PROBE
  synergy::testing::startupProbePhase("i18n-ready");
#endif

  // Add Command Line Options
  auto helpOption = QCommandLineOption({"h", "help"}, "Display Help on the command line");
  auto versionOption = QCommandLineOption({"v", "version"}, "Display version information");
  auto resetOption = QCommandLineOption("reset", "Reset all settings");

  QCommandLineParser parser;
  parser.setSingleDashWordOptionMode(QCommandLineParser::ParseAsLongOptions);
  parser.addOption(helpOption);
  parser.addOption(versionOption);
  parser.addOption(resetOption);
  parser.parse(QCoreApplication::arguments());

  if (!parser.errorText().isEmpty()) {
    qCritical().noquote() << parser.errorText() << "\n"
                          << QCoreApplication::translate("EngineLogMessages", "Use --help for more information.");
    return s_exitArgs;
  }

  if (parser.isSet(helpOption)) {
    QTextStream(stdout) << kHeader << QStringLiteral("  %1\n\n").arg(kAppDescription)
                        << parser.helpText().replace(QApplication::applicationFilePath(), kAppId);
    return s_exitSuccess;
  }

  if (parser.isSet(versionOption)) {
    QTextStream(stdout) << kHeader << kCopyright << '\n';
    return s_exitSuccess;
  }

  const auto socketName = synergy::runtime::runtimeInstanceKey(QString::fromUtf8(kGuiSocketName));
#if defined(Q_OS_MACOS)
  using synergy::platform::macos::InstanceStatus;
  auto instance = synergy::platform::macos::acquireGuiInstance(socketName);
  if (instance.status == InstanceStatus::Duplicate)
    return s_exitDuplicate;
  if (instance.status != InstanceStatus::Primary) {
    const auto message = instance.status == InstanceStatus::Busy
                             ? QObject::tr("Another %1 instance is starting or unavailable.")
                             : QObject::tr("%1 could not start.");
    qCritical().noquote() << message.arg(kAppName) << QCoreApplication::translate("EngineLogMessages", instance.detail);
    QMessageBox::critical(nullptr, kAppName, message.arg(kAppName));
    return s_exitFailed;
  }
#else
  // Create a shared memory segment with a unique key
  // This is to prevent a new instance from running if one is already running
  QSharedMemory sharedMemory(socketName);

  // Attempt to attach first and detach in order to clean up stale shm chunks
  // This can happen if the previous instance was killed or crashed
  if (sharedMemory.attach())
    sharedMemory.detach();

  // If we can create 1 byte of SHM we are the only instance
  if (!sharedMemory.create(1)) {
    // Ping the running instance to have it show itself
    QLocalSocket socket;
    socket.connectToServer(socketName, QLocalSocket::ReadOnly);
    // A local-socket connect completes immediately or the peer is gone;
    // do not stall startup on the multi-second default timeout.
    if (!socket.waitForConnected(1000)) {
      // If we can't connect to the other instance tell the user its running.
      // This should never happen but just incase we should show something
      QMessageBox::information(nullptr, kAppName, QObject::tr("%1 is already running").arg(kAppName));
    }
    socket.disconnectFromServer();
    return s_exitDuplicate;
  }
#endif

#ifdef SYNERGY_STARTUP_PROBE
  synergy::testing::startupProbePhase("instance-ready");
#endif

  if (!synergy::platform::isMac() && qEnvironmentVariable("XDG_CURRENT_DESKTOP") != QLatin1String("KDE")) {
    QApplication::setStyle("fusion");
  }

  // Sets the fallback icon path and fallback theme
  updateIconTheme();

  qInstallMessageHandler(synergy::gui::messages::messageHandler);
  // QT_TRANSLATE_NOOP 只标记源串，不做运行时翻译；要出中文得用
  // QCoreApplication::translate。原来的 "%s v%s" 带了应用名，这里保留。
  qInfo().noquote() << QCoreApplication::translate("EngineLogMessages", "%1 %2").arg(kAppName, kDisplayVersion);

#if defined(Q_OS_MACOS)

  if (app.applicationDirPath().startsWith("/Volumes/")) {
    QString msgBody = QObject::tr(
        "Please drag %1 to the Applications folder, "
        "and open it from there."
    );
    QMessageBox::information(nullptr, kAppName, msgBody.arg(kAppName));
    return 1;
  }

  // 配置界面不需要辅助功能权限；仅实际启动 core 时由 MainWindow 检查。
#endif

  // --no-reset
  if (parser.isSet(resetOption)) {
    diagnostic::clearSettings(false);
  }

#if defined(Q_OS_MACOS)
  MainWindow mainWindow(socketName, std::move(instance.activationServer));
#else
  MainWindow mainWindow(socketName);
#endif
  mainWindow.open();
#ifdef SYNERGY_STARTUP_PROBE
  synergy::testing::startupProbePhase("mainwindow-ready");
  synergy::testing::startupProbeWindowReady(&mainWindow);
#endif

#ifdef SYNERGY_EXTRA_HEADER
  if (!synergy::hooks::onAppStart()) {
    return s_exitFailed;
  }
#endif

#ifdef SYNERGY_STARTUP_PROBE
  synergy::testing::startupProbePhase("appstart-ready");
#endif
  const int exitCode = QApplication::exec();
#ifdef SYNERGY_STARTUP_PROBE
  synergy::testing::startupProbeFinished(exitCode);
#endif
  return exitCode;
}

int main(int argc, char *argv[])
{
#ifdef SYNERGY_UNIFIED_WINDOWS_MAIN
  if (argc > 1) {
    const std::string_view selector(argv[1]);
    if (selector == kWindowsCoreArgument)
      return synergy::windows::runCore(argc, argv);
    if (selector == kWindowsServiceArgument)
      return synergy::windows::runService(argc, argv);
  }
#endif
  const int exitCode = runGui(argc, argv);
#ifdef Q_OS_MACOS
  if (exitCode == s_exitSuccess && !diagnostic::launchPendingRestart())
    return s_exitFailed;
#endif
  return exitCode;
}
