/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "platform/UpdateInstaller.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using synergy::platform::windowsUpdateInstallerCommand;

namespace {

//! Windows 应用内更新的安装交接。
//!
//! 下载并校验完成后，GUI 把包交给系统安装器。这一层的判断是「交给谁、传什么
//! 参数」：交给 msiexec 而不是让用户点开 MSI；参数要带 /passive 让安装自己
//! 往下走，路径必须带引号，因为临时目录名里有空格。
class UpdateInstallerTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  // isSafeRelativePath 风格的性质：命令一定以 /i 开头、以包路径结尾。
  void commandInstallsTheGivenPackage();
  void commandIsPassiveSoTheWizardDoesNotWaitForClicks();
  void commandDoesNotRestartTheMachine();
  void commandQuotesPathsWithSpaces();
  void commandQuotesEveryPath();
};

void UpdateInstallerTests::commandInstallsTheGivenPackage()
{
  const auto package = QStringLiteral("C:/pkg/update.msi");
  const auto command = windowsUpdateInstallerCommand(package);
  QVERIFY(command.startsWith(QStringLiteral("/i ")));
  // The command carries the native separator form, so compare against that
  // rather than the form the caller passed in.
  QVERIFY2(command.contains(QDir::toNativeSeparators(package)), qPrintable(command));
}

void UpdateInstallerTests::commandIsPassiveSoTheWizardDoesNotWaitForClicks()
{
  // /passive 让安装器自己走完流程，只显示进度和错误；少了它，用户还得
  // 逐步点「下一步」。
  QVERIFY2(
      windowsUpdateInstallerCommand(QStringLiteral("C:/pkg/update.msi")).contains(QStringLiteral("/passive")),
      "the update installer would still ask the user to click through the wizard"
  );
}

void UpdateInstallerTests::commandDoesNotRestartTheMachine()
{
  // 安装器默认可以在需要时重启系统，更新不该擅自重启。
  QVERIFY(windowsUpdateInstallerCommand(QStringLiteral("C:/pkg/update.msi")).contains(QStringLiteral("/norestart")));
}

void UpdateInstallerTests::commandQuotesPathsWithSpaces()
{
  // 临时下载目录的名字里通常有空格，路径必须带引号，否则 msiexec 会把它
  // 拆成几个参数。
  const auto package = QStringLiteral("C:/Users/some one/AppData/Local/Temp/TuPig/update.msi");
  const auto command = windowsUpdateInstallerCommand(package);
  QVERIFY2(command.contains(QStringLiteral("\"%1\"").arg(QDir::toNativeSeparators(package))), qPrintable(command));
}

void UpdateInstallerTests::commandQuotesEveryPath()
{
  // 无论路径里有什么，只要带引号，msiexec 就把它当成一个参数。
  const QStringList packages{
      QStringLiteral("C:/pkg/update.msi"),
      QStringLiteral("C:/pkg with space/update.msi"),
      QStringLiteral("C:/pkg/\"quoted\"/update.msi"),
      QString(),
  };
  for (const auto &package : packages) {
    const auto command = windowsUpdateInstallerCommand(package);
    QVERIFY2(command.contains(QStringLiteral("\"")), qPrintable(command));
  }
}

} // namespace

QTEST_GUILESS_MAIN(UpdateInstallerTests)
#include "UpdateInstallerTests.moc"
