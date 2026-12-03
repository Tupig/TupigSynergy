/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "platform/win32/WindowsDataPaths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

class WindowsDataPathsTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void createsAndReopensOnlyCurrentAccount()
  {
    QTemporaryDir parent;
    QVERIFY(parent.isValid());

    const auto sid = QString::fromStdWString(synergy::platform::windowsProcessSid());
    QVERIFY(!sid.isEmpty());
    const auto expected = parent.filePath(sid);
    QCOMPARE(synergy::platform::windowsAccountDirectory(parent.path()), expected);
    QVERIFY(QFileInfo(expected).isDir());
    QCOMPARE(synergy::platform::windowsAccountDirectory(parent.path()), expected);
  }

  void rejectsAFileAtAccountPath()
  {
    QTemporaryDir parent;
    QVERIFY(parent.isValid());

    const auto sid = QString::fromStdWString(synergy::platform::windowsProcessSid());
    QVERIFY(!sid.isEmpty());
    QFile unexpected(parent.filePath(sid));
    QVERIFY(unexpected.open(QIODevice::WriteOnly));
    unexpected.close();
    QVERIFY(synergy::platform::windowsAccountDirectory(parent.path()).isEmpty());
    QVERIFY(QFileInfo(unexpected.fileName()).isFile());
  }

  void serviceInputCanBeReadButNotReplacedUntilUnpinned()
  {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto inputDir = root.filePath(QStringLiteral("shared/service-input"));
    QVERIFY(QDir().mkpath(inputDir));
    const auto inputPath = QDir(inputDir).filePath(QStringLiteral("core.conf"));
    {
      QFile file(inputPath);
      QVERIFY(file.open(QIODevice::WriteOnly));
      QCOMPARE(file.write("expected"), 8);
    }

    {
      const synergy::platform::WindowsServiceInputPin pin(inputPath);
      QVERIFY(pin.isValid());
      QFile file(inputPath);
      QVERIFY(file.open(QIODevice::ReadOnly));
      QCOMPARE(file.readAll(), QByteArray("expected"));
      file.close();
      QVERIFY(!QFile::remove(inputPath));
      QVERIFY(!QDir().rename(inputDir, inputDir + QStringLiteral("-relocated")));
    }

    QVERIFY(QFile::remove(inputPath));
    QVERIFY(QDir().rename(inputDir, inputDir + QStringLiteral("-relocated")));
  }
};

QTEST_GUILESS_MAIN(WindowsDataPathsTests)

#include "WindowsDataPathsTests.moc"
