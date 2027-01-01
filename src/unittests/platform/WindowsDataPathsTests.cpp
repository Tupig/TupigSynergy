/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "platform/win32/WindowsDataPaths.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <windows.h>

using synergy::platform::windowsAccountDirectory;
using synergy::platform::windowsIsPlainDirectory;
using synergy::platform::windowsProcessSid;
using synergy::platform::windowsServiceInputIsRegularFile;

namespace {

//! 创建一个指向 target 的目录联接。
//!
//! 联接和符号链接都是重解析点，但联接普通用户就能建，符号链接要特权。
bool createJunction(const QString &target, const QString &link)
{
  const auto targetNative = QDir::toNativeSeparators(target);
  const auto linkNative = QDir::toNativeSeparators(link);
  const auto command = QStringLiteral("cmd /c mklink /J \"%1\" \"%2\"").arg(linkNative, targetNative);
  QProcess process;
  process.start(
      QStringLiteral("cmd"),
      {QStringLiteral("/c"), QStringLiteral("mklink"), QStringLiteral("/J"), linkNative, targetNative}
  );
  if (!process.waitForFinished(10000)) {
    process.kill();
    return false;
  }
  return process.exitCode() == 0;
}

} // namespace

//! Windows 数据路径的行为。
//!
//! 安装后的应用数据目录放在非系统盘，权限必须只给当前账号。这里验证的是
//! 目录归属和「不能被重解析点替换」这两条边界——写错就是别的用户能读写
//! 自己的配置，或者服务输入文件被换成别的东西。
class WindowsDataPathsTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void initTestCase();
  void cleanupTestCase();

  void plainDirectoryIsAccepted();
  void plainDirectoryRejectsFiles();
  void plainDirectoryRejectsMissingPaths();
  void plainDirectoryRejectsReparsePoints();

  void accountDirectoryIsCreatedForCurrentAccount();
  void accountDirectoryRejectsNonPlainParent();
  void accountDirectoryRejectsMissingParent();

  void serviceInputAcceptsRegularFile();
  void serviceInputRejectsMissingFile();
  void serviceInputRejectsDirectory();
  void serviceInputRejectsHardLinkedFile();
  void serviceInputRejectsReparsePoint();

  void processSidIsNotEmpty();

private:
  QTemporaryDir m_dir;
};

void WindowsDataPathsTests::initTestCase()
{
  QVERIFY(m_dir.isValid());
}

void WindowsDataPathsTests::cleanupTestCase()
{
}

void WindowsDataPathsTests::plainDirectoryIsAccepted()
{
  QVERIFY(windowsIsPlainDirectory(m_dir.path()));
}

void WindowsDataPathsTests::plainDirectoryRejectsFiles()
{
  const auto file = QDir(m_dir.path()).filePath(QStringLiteral("plain.txt"));
  QFile handle(file);
  QVERIFY(handle.open(QIODevice::WriteOnly));
  handle.write("x");
  handle.close();

  QVERIFY(!windowsIsPlainDirectory(file));
}

void WindowsDataPathsTests::plainDirectoryRejectsMissingPaths()
{
  const auto missing = QDir(m_dir.path()).filePath(QStringLiteral("not-there"));
  QVERIFY(!windowsIsPlainDirectory(missing));
}

void WindowsDataPathsTests::plainDirectoryRejectsReparsePoints()
{
  const auto target = QDir(m_dir.path()).filePath(QStringLiteral("target"));
  QVERIFY(QDir().mkpath(target));
  const auto link = QDir(m_dir.path()).filePath(QStringLiteral("link"));

  // 用目录联接而不是符号链接：普通用户就能建，不用跳过。
  QVERIFY2(createJunction(target, link), "a directory junction could not be created");

  // 指向目录的联接不是普通目录。
  QVERIFY(!windowsIsPlainDirectory(link));
}

void WindowsDataPathsTests::accountDirectoryIsCreatedForCurrentAccount()
{
  const auto parent = QDir(m_dir.path()).filePath(QStringLiteral("data"));
  QVERIFY(QDir().mkpath(parent));

  const auto account = windowsAccountDirectory(parent);
  QVERIFY2(!account.isEmpty(), "the account directory should be created for the current account");
  QVERIFY(QDir(account).exists());
  // 目录名就是当前账号的 SID。
  QCOMPARE(QFileInfo(account).fileName(), QString::fromStdWString(windowsProcessSid()));
}

void WindowsDataPathsTests::accountDirectoryRejectsNonPlainParent()
{
  // 父目录不是普通目录时不能建账号目录。
  const auto file = QDir(m_dir.path()).filePath(QStringLiteral("not-a-dir.txt"));
  QFile handle(file);
  QVERIFY(handle.open(QIODevice::WriteOnly));
  handle.close();

  QVERIFY(windowsAccountDirectory(file).isEmpty());
}

void WindowsDataPathsTests::accountDirectoryRejectsMissingParent()
{
  const auto missing = QDir(m_dir.path()).filePath(QStringLiteral("no-such-parent"));
  QVERIFY(windowsAccountDirectory(missing).isEmpty());
}

void WindowsDataPathsTests::serviceInputAcceptsRegularFile()
{
  const auto file = QDir(m_dir.path()).filePath(QStringLiteral("service-input.txt"));
  QFile handle(file);
  QVERIFY(handle.open(QIODevice::WriteOnly));
  handle.write("payload");
  handle.close();

  QVERIFY(windowsServiceInputIsRegularFile(file));
}

void WindowsDataPathsTests::serviceInputRejectsMissingFile()
{
  const auto missing = QDir(m_dir.path()).filePath(QStringLiteral("absent-input.txt"));
  QVERIFY(!windowsServiceInputIsRegularFile(missing));
}

void WindowsDataPathsTests::serviceInputRejectsDirectory()
{
  const auto dir = QDir(m_dir.path()).filePath(QStringLiteral("a-directory"));
  QVERIFY(QDir().mkpath(dir));
  QVERIFY(!windowsServiceInputIsRegularFile(dir));
}

void WindowsDataPathsTests::serviceInputRejectsHardLinkedFile()
{
  const auto first = QDir(m_dir.path()).filePath(QStringLiteral("link-a.txt"));
  const auto second = QDir(m_dir.path()).filePath(QStringLiteral("link-b.txt"));
  QFile handle(first);
  QVERIFY(handle.open(QIODevice::WriteOnly));
  handle.write("payload");
  handle.close();

  // 硬链接的文件有多个链接数，不是普通单链接文件。
  QVERIFY(CreateHardLinkW(
      reinterpret_cast<LPCWSTR>(second.toStdWString().c_str()),
      reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(first).toStdWString().c_str()), nullptr
  ));
  QVERIFY(!windowsServiceInputIsRegularFile(first));
}

void WindowsDataPathsTests::serviceInputRejectsReparsePoint()
{
  const auto target = QDir(m_dir.path()).filePath(QStringLiteral("regular-target.txt"));
  QFile handle(target);
  QVERIFY(handle.open(QIODevice::WriteOnly));
  handle.write("payload");
  handle.close();

  // 文件的符号链接要特权，普通用户建不了。改用目录联接：把文件放在联接
  // 指向的目录里，路径上出现重解析点，同样要被拒绝。
  const auto realDir = QDir(m_dir.path()).filePath(QStringLiteral("real-dir"));
  QVERIFY(QDir().mkpath(realDir));
  const auto pinned = QDir(realDir).filePath(QStringLiteral("pinned.txt"));
  QFile pinnedHandle(pinned);
  QVERIFY(pinnedHandle.open(QIODevice::WriteOnly));
  pinnedHandle.write("payload");
  pinnedHandle.close();

  const auto link = QDir(m_dir.path()).filePath(QStringLiteral("linked-dir"));
  QVERIFY2(createJunction(realDir, link), "a directory junction could not be created");

  const auto throughLink = QDir(link).filePath(QStringLiteral("pinned.txt"));
  QVERIFY(!windowsServiceInputIsRegularFile(throughLink));
}

void WindowsDataPathsTests::processSidIsNotEmpty()
{
  QVERIFY(!windowsProcessSid().empty());
}

QTEST_GUILESS_MAIN(WindowsDataPathsTests)
#include "WindowsDataPathsTests.moc"
