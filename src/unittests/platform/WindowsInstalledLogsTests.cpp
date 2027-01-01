/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "platform/win32/WindowsInstalledLogs.h"

#include <QTest>

using synergy::platform::isWindowsMsiLayout;
using synergy::platform::windowsInstalledCoreLogDirectory;
using synergy::platform::windowsInstalledLogDirectory;

//! 已安装日志目录的定位。
//!
//! 日志目录只在 MSI 安装的布局里才存在：可执行文件在 <安装根>\bin 下，
//! 旁边有 synergy.install 标记文件。开发构建没有这个布局，日志必须落到
//! 别处——写进安装目录会让开发时的日志污染用户的正式安装。
//!
//! 测试进程本身不在 MSI 布局里，所以这里覆盖的是「不在布局时不给目录」
//! 这条边界；布局内的行为由 CI 的安装测试覆盖。
class WindowsInstalledLogsTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void testProcessIsNotInMsiLayout();
  void logDirectoryIsEmptyOutsideMsiLayout();
  void coreLogDirectoryIsEmptyOutsideMsiLayout();
  void serviceLogDirectoryIsEmptyOutsideMsiLayout();
};

void WindowsInstalledLogsTests::testProcessIsNotInMsiLayout()
{
  // 测试可执行文件在构建目录里，不在 <安装根>\bin 下。
  QVERIFY2(!isWindowsMsiLayout(), "the test executable must not look like an installed layout");
}

void WindowsInstalledLogsTests::logDirectoryIsEmptyOutsideMsiLayout()
{
  QVERIFY(windowsInstalledLogDirectory(false).isEmpty());
}

void WindowsInstalledLogsTests::coreLogDirectoryIsEmptyOutsideMsiLayout()
{
  QVERIFY(windowsInstalledCoreLogDirectory(true).isEmpty());
  QVERIFY(windowsInstalledCoreLogDirectory(false).isEmpty());
}

void WindowsInstalledLogsTests::serviceLogDirectoryIsEmptyOutsideMsiLayout()
{
  QVERIFY(windowsInstalledLogDirectory(true).isEmpty());
}

QTEST_GUILESS_MAIN(WindowsInstalledLogsTests)
#include "WindowsInstalledLogsTests.moc"
