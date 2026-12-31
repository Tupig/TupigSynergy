/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "platform/UpdateInstaller.h"

#include <QDir>

#if !defined(WIN32_LEAN_AND_MEAN)
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <shellapi.h>

namespace synergy::platform {

namespace {

//! Absolute path of the Windows installer service executable.
QString msiexecPath()
{
  wchar_t systemDirectory[MAX_PATH]{};
  const auto length = GetSystemDirectoryW(systemDirectory, MAX_PATH);
  if (length == 0 || length >= MAX_PATH)
    return {};
  return QDir(QString::fromWCharArray(systemDirectory)).filePath(QStringLiteral("msiexec.exe"));
}

} // namespace

QString windowsUpdateInstallerCommand(const QString &packagePath)
{
  // /passive shows progress and errors but does not ask the user to click
  // through the wizard; /norestart keeps the installer from rebooting the
  // machine on its own. The package path is quoted because it usually lives
  // under a temporary directory whose name contains a space.
  return QStringLiteral("/i \"%1\" /passive /norestart").arg(QDir::toNativeSeparators(packagePath));
}

UpdateInstallResult
launchUpdateInstaller(const QString &packagePath, const QString &, const QTemporaryDir &, QString *error)
{
  const auto installer = msiexecPath();
  if (installer.isEmpty()) {
    if (error != nullptr)
      *error = QStringLiteral("Could not locate the Windows system directory.");
    return UpdateInstallResult::Failed;
  }

  // runas keeps the Windows elevation prompt in front of the user; the
  // installer needs administrative rights to replace the application files.
  const auto arguments = windowsUpdateInstallerCommand(packagePath);
  const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(
      nullptr, L"runas", reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(installer).utf16()),
      reinterpret_cast<LPCWSTR>(arguments.utf16()), nullptr, SW_SHOWNORMAL
  ));

  // ShellExecute 成功时返回大于 32 的值。
  if (result > 32) {
    return UpdateInstallResult::Launched;
  }

  if (error != nullptr) {
    *error = QStringLiteral("ShellExecuteW failed with code %1").arg(static_cast<qlonglong>(result));
  }
  return UpdateInstallResult::Failed;
}

} // namespace synergy::platform
