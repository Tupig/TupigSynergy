/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2024 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "Diagnostic.h"

#include "common/Settings.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>

namespace synergy::gui::diagnostic {

#ifdef Q_OS_MACOS
namespace {
QString s_restartProgram;
QStringList s_restartArguments;
QString s_restartFailure;
} // namespace

bool launchPendingRestart()
{
  if (s_restartProgram.isEmpty())
    return true;
  QProcess process;
  process.setProgram(s_restartProgram);
  process.setArguments(s_restartArguments);
  // A detached successor cannot rely on the outgoing process's console pipes.
  const auto nullDevice = QProcess::nullDevice();
  process.setStandardInputFile(nullDevice);
  process.setStandardOutputFile(nullDevice);
  process.setStandardErrorFile(nullDevice);
  if (process.startDetached())
    return true;
  qCritical().noquote() << s_restartFailure;
  return false;
}
#endif

void restart()
{
  QString program = QCoreApplication::applicationFilePath();
  QStringList arguments = QCoreApplication::arguments();

  // look for and remove --reset option if found
  if (int resetIndex = arguments.indexOf("--reset"); resetIndex != -1)
    arguments.removeAt(resetIndex);

  qInfo().noquote() << QCoreApplication::translate("GuiLogMessages", "launching new process: %1").arg(program);
#ifdef Q_OS_MACOS
  // main launches this after both the outgoing window and its lock are destroyed.
  s_restartProgram = program;
  s_restartArguments = arguments.mid(1);
  s_restartFailure = QCoreApplication::translate("GuiLogMessages", "Could not restart %1.").arg(program);
#else
  QProcess::startDetached(program, arguments);
#endif

  qDebug().noquote() << QCoreApplication::translate("EngineLogMessages", "exiting current process");
  ;
  QCoreApplication::exit();
}

void clearSettings(bool enableRestart)
{
  qDebug().noquote() << QCoreApplication::translate("EngineLogMessages", "clearing settings");
  ;
  Settings::proxy().clear();

  // Reset the windowGeometry
  Settings::setValue(Settings::Gui::WindowGeometry);

  // save but do not emit saving signal which will prevent the current state of
  // the app config and server configs from being applied.
  Settings::save(false);

  // Capture this before the file disappears. On installed Windows,
  // settingsPath() is ProgramData, while the user profile is next to the
  // settings file. After the portable file is gone, isPortableMode() would
  // also flip to false.
  const auto settingsFile = Settings::settingsFile();
  const auto profilePath = QFileInfo(settingsFile).absolutePath();
  const bool portable = Settings::isPortableMode();
#ifndef Q_OS_WIN
  (void)portable;
#endif

  // Remove only files this application owns.  Never remove the directory
  // recursively: in portable mode it is the user's own folder and may hold
  // unrelated files (data loss), and in system scope it is ProgramData with
  // the IPC token, service config, and TLS material for every user.
  qInfo().noquote() << QCoreApplication::translate("GuiLogMessages", "removing settings file: %1").arg(settingsFile);
  if (QFile::exists(settingsFile) && !QFile::remove(settingsFile))
    qWarning().noquote(
    ) << QCoreApplication::translate("GuiLogMessages", "cannot remove settings file: %1").arg(settingsFile);

  // When the settings file is in the user scope (all platforms except
  // installed Windows), the TLS material sits in an app-owned directory next
  // to it.  Clear only that directory, never anything else in the folder.
  if (Settings::settingsPath() == profilePath) {
    const auto tlsDir = Settings::tlsDir();
    if (QDir(tlsDir).exists()) {
      qInfo().noquote() << QCoreApplication::translate("GuiLogMessages", "removing tls directory: %1").arg(tlsDir);
      if (!QDir(tlsDir).removeRecursively())
        qWarning().noquote(
        ) << QCoreApplication::translate("GuiLogMessages", "cannot remove tls directory: %1").arg(tlsDir);
    }
  }

#ifdef Q_OS_WIN
  if (portable) {
    if (QDir().mkpath(profilePath)) {
      QFile file(settingsFile);
      if (!file.open(QIODevice::WriteOnly))
        qWarning().noquote(
        ) << QCoreApplication::translate("GuiLogMessages", "cannot recreate portable settings file: %1")
                 .arg(settingsFile);
      else {
        file.write(" ", 1);
        file.close();
      }
    } else {
      qWarning().noquote(
      ) << QCoreApplication::translate("GuiLogMessages", "cannot recreate portable settings directory: %1")
               .arg(profilePath);
    }
  }
#endif

  if (enableRestart) {
    qDebug().noquote() << QCoreApplication::translate("EngineLogMessages", "restarting");
    ;
    restart();
  } else {
    qDebug().noquote() << QCoreApplication::translate("EngineLogMessages", "skipping restart");
    ;
  }
}

} // namespace synergy::gui::diagnostic
