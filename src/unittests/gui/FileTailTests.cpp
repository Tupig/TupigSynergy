/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "gui/FileTail.h"

#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QSignalBlocker>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using synergy::gui::FileTail;

namespace {
void writeFile(const QString &path, const QString &text, QIODevice::OpenMode mode = QIODevice::WriteOnly)
{
  QFile file(path);
  QVERIFY2(file.open(mode | QIODevice::Text), qPrintable(file.errorString()));
  const auto bytes = text.toUtf8();
  QCOMPARE(file.write(bytes), bytes.size());
}

bool retireFixtureWatch(QFileSystemWatcher &watcher, const QString &path)
{
  const QSignalBlocker block(&watcher);
  if (watcher.files().contains(path))
    watcher.removePath(path);
  // Wait for asynchronous native retirement while suppressing FileTail callbacks.
  return QTest::qWaitFor([&] { return !watcher.files().contains(path); }, 2000);
}

QStringList lines(const QSignalSpy &spy)
{
  QStringList result;
  for (const auto &arguments : spy)
    result.append(arguments.at(0).toString());
  return result;
}
} // namespace

class FileTailTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void followsFirstCreation();
  void followsRotationAndRecreation_data();
  void followsRotationAndRecreation();
  void watchRearmAfterDirectoryRead();
  void replacementWithIdenticalPrefix();
  void handlesAppendAndTruncation();
  void switchesPath();
  void followsRotatingDirectory();
  void reconcilesDirectoryWithoutWatcherSignals();
  void followsOnlySelectedFileAfterLeavingDirectory();
  void handlesDirectoryNotificationForTrackedFile();
  void waitsForCompleteUtf8Line_data();
  void waitsForCompleteUtf8Line();
  void limitsOversizeRecords_data();
  void limitsOversizeRecords();
};

void FileTailTests::followsFirstCreation()
{
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("service.log"));
  FileTail tail(path);
  QSignalSpy spy(&tail, &FileTail::newLine);

  writeFile(path, QStringLiteral("first\n"));
  const QStringList expected{QStringLiteral("first")};
  QTRY_COMPARE_WITH_TIMEOUT(lines(spy), expected, 2000);
}

void FileTailTests::followsRotationAndRecreation_data()
{
  QTest::addColumn<int>("pause");
  QTest::newRow("immediate") << 0;
  QTest::newRow("delayed") << 200;
}

void FileTailTests::followsRotationAndRecreation()
{
  QFETCH(int, pause);
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString path = temp.filePath(QStringLiteral("service.log"));
  writeFile(path, QStringLiteral("old\n"));
  FileTail tail(path);
  QSignalSpy spy(&tail, &FileTail::newLine);

  QVERIFY(QFile::rename(path, temp.filePath(QStringLiteral("service.log.1"))));
  if (pause > 0)
    QTest::qWait(pause);
  writeFile(path, QStringLiteral("replacement\n"));
  QTRY_COMPARE_WITH_TIMEOUT(lines(spy), QStringList({QStringLiteral("replacement")}), 2000);
  writeFile(path, QStringLiteral("later\n"), QIODevice::Append);
  const QStringList expected{QStringLiteral("replacement"), QStringLiteral("later")};
  QTRY_COMPARE_WITH_TIMEOUT(lines(spy), expected, 2000);
}

void FileTailTests::watchRearmAfterDirectoryRead()
{
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("service.log"));
  writeFile(path, QStringLiteral("old\n"));
  FileTail tail(path);
  QSignalSpy spy(&tail, &FileTail::newLine);
  auto *watcher = tail.findChild<QFileSystemWatcher *>();
  QVERIFY(watcher && watcher->files().contains(path));
  QVERIFY(QFile::rename(path, temp.filePath(QStringLiteral("service.log.1"))));
  writeFile(path, QStringLiteral("replacement\n"));
  QVERIFY(QMetaObject::invokeMethod(watcher, "directoryChanged", Qt::DirectConnection, Q_ARG(QString, temp.path())));
  QCOMPARE(lines(spy).join('|'), QStringLiteral("replacement"));
  QVERIFY(retireFixtureWatch(*watcher, path));
  QVERIFY(QMetaObject::invokeMethod(watcher, "fileChanged", Qt::DirectConnection, Q_ARG(QString, path)));
  QVERIFY(watcher->files().contains(path));
  QCOMPARE(lines(spy).join('|'), QStringLiteral("replacement"));
}

void FileTailTests::replacementWithIdenticalPrefix()
{
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("service.log"));
  writeFile(path, QStringLiteral("same\n"));
  FileTail tail(path);
  QSignalSpy spy(&tail, &FileTail::newLine);
  auto *watcher = tail.findChild<QFileSystemWatcher *>();
  QVERIFY(watcher && watcher->files().contains(path));
  QVERIFY(QFile::rename(path, temp.filePath(QStringLiteral("service.log.1"))));
  writeFile(path, QStringLiteral("same\nfresh\n"));
  QVERIFY(retireFixtureWatch(*watcher, path));
  QVERIFY(QMetaObject::invokeMethod(watcher, "fileChanged", Qt::DirectConnection, Q_ARG(QString, path)));
  QCOMPARE(lines(spy).join('|'), QStringLiteral("same|fresh"));
}

void FileTailTests::handlesAppendAndTruncation()
{
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString path = temp.filePath(QStringLiteral("service.log"));
  writeFile(path, QStringLiteral("old\n"));
  FileTail tail(path);
  QSignalSpy spy(&tail, &FileTail::newLine);

  writeFile(path, QStringLiteral("连接成功\n"), QIODevice::Append);
  QTRY_COMPARE_WITH_TIMEOUT(lines(spy), QStringList({QStringLiteral("连接成功")}), 2000);
  spy.clear();
  writeFile(path, QStringLiteral("reset\n"));
  QTRY_COMPARE_WITH_TIMEOUT(lines(spy), QStringList({QStringLiteral("reset")}), 2000);
}

void FileTailTests::switchesPath()
{
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString first = temp.filePath(QStringLiteral("first.log"));
  const QString second = temp.filePath(QStringLiteral("second.log"));
  writeFile(first, QStringLiteral("first\n"));
  writeFile(second, QStringLiteral("second\n"));
  FileTail tail(first);
  QSignalSpy spy(&tail, &FileTail::newLine);
  tail.setWatchedFile(second);
  writeFile(second, QStringLiteral("later\n"), QIODevice::Append);
  QTRY_COMPARE_WITH_TIMEOUT(lines(spy), QStringList({QStringLiteral("later")}), 2000);
}

void FileTailTests::followsRotatingDirectory()
{
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const auto first = temp.filePath(QStringLiteral("20261128120000.log"));
  writeFile(first, QStringLiteral("old\n"));
  FileTail tail(temp.path());
  QSignalSpy spy(&tail, &FileTail::newLine);
  writeFile(first, QStringLiteral("tail\n"), QIODevice::Append);
  QTRY_COMPARE_WITH_TIMEOUT(lines(spy), QStringList({QStringLiteral("tail")}), 2000);
  spy.clear();
  const auto second = temp.filePath(QStringLiteral("20261128120001.log"));
  writeFile(second, QStringLiteral("new\n"));
  writeFile(first, QStringLiteral("late\n"), QIODevice::Append);
  QTRY_COMPARE_WITH_TIMEOUT(lines(spy), QStringList({QStringLiteral("late"), QStringLiteral("new")}), 2000);
}

void FileTailTests::reconcilesDirectoryWithoutWatcherSignals()
{
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const auto first = temp.filePath(QStringLiteral("20261128120000.log"));
  const auto second = temp.filePath(QStringLiteral("20261128120001.log"));
  writeFile(first, QStringLiteral("existing\n"));
  FileTail tail(temp.path());
  auto *watcher = tail.findChild<QFileSystemWatcher *>();
  QVERIFY(watcher);
  const QSignalBlocker block(watcher);
  QSignalSpy spy(&tail, &FileTail::newLine);

  writeFile(first, QStringLiteral("第一"), QIODevice::Append);
  QVERIFY(QMetaObject::invokeMethod(&tail, "handlePathChanged", Qt::DirectConnection, Q_ARG(QString, temp.path())));
  QVERIFY(spy.isEmpty());
  writeFile(first, QStringLiteral("行\n"), QIODevice::Append);
  const QStringList firstExpected{QStringLiteral("第一行")};
  QTRY_COMPARE_WITH_TIMEOUT(lines(spy), firstExpected, 3000);

  writeFile(first, QStringLiteral("before rotation\n"), QIODevice::Append);
  writeFile(second, QStringLiteral("new segment\n"));
  const QStringList expected{
      QStringLiteral("第一行"), QStringLiteral("before rotation"), QStringLiteral("new segment")
  };
  QTRY_COMPARE_WITH_TIMEOUT(lines(spy), expected, 3000);
  QVERIFY(QMetaObject::invokeMethod(&tail, "handlePathChanged", Qt::DirectConnection, Q_ARG(QString, temp.path())));
  QCOMPARE(lines(spy), expected);
}

void FileTailTests::followsOnlySelectedFileAfterLeavingDirectory()
{
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const auto first = temp.filePath(QStringLiteral("20261128120000.log"));
  const auto second = temp.filePath(QStringLiteral("20261128120001.log"));
  writeFile(first, QStringLiteral("existing\n"));
  FileTail tail(temp.path());
  auto *watcher = tail.findChild<QFileSystemWatcher *>();
  QVERIFY(watcher);
  const QSignalBlocker block(watcher);
  QSignalSpy spy(&tail, &FileTail::newLine);

  tail.setWatchedFile(first);
  writeFile(second, QStringLiteral("different segment\n"));
  writeFile(first, QStringLiteral("selected file\n"), QIODevice::Append);
  QVERIFY(QMetaObject::invokeMethod(&tail, "handlePathChanged", Qt::DirectConnection, Q_ARG(QString, temp.path())));
  const QStringList expected{QStringLiteral("selected file")};
  QCOMPARE(lines(spy), expected);
}

void FileTailTests::handlesDirectoryNotificationForTrackedFile()
{
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("service.log"));
  writeFile(path, QStringLiteral("before\n"));
  FileTail tail(path);
  QSignalSpy spy(&tail, &FileTail::newLine);

  writeFile(path, QStringLiteral("after\n"), QIODevice::Append);
  auto *watcher = tail.findChild<QFileSystemWatcher *>();
  QVERIFY(watcher != nullptr);
  QVERIFY(QMetaObject::invokeMethod(watcher, "directoryChanged", Qt::DirectConnection, Q_ARG(QString, temp.path())));
  QCOMPARE(lines(spy), QStringList({QStringLiteral("after")}));
  QVERIFY(QMetaObject::invokeMethod(watcher, "directoryChanged", Qt::DirectConnection, Q_ARG(QString, temp.path())));
  QCOMPARE(lines(spy), QStringList({QStringLiteral("after")}));
}

void FileTailTests::waitsForCompleteUtf8Line_data()
{
  QTest::addColumn<bool>("directory");
  QTest::newRow("single-file") << false;
  QTest::newRow("segmented") << true;
}

void FileTailTests::waitsForCompleteUtf8Line()
{
  QFETCH(bool, directory);
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("20261128120000.log"));
  writeFile(path, QStringLiteral("before\n"));
  FileTail tail(directory ? temp.path() : path);
  QSignalSpy spy(&tail, &FileTail::newLine);
  auto *watcher = tail.findChild<QFileSystemWatcher *>();
  QVERIFY(watcher != nullptr);

  const auto expected = QStringLiteral("服务端已就绪");
  const auto wire = expected.toUtf8() + "\r\n";
  QFile file(path);
  QVERIFY(file.open(QIODevice::Append));
  QCOMPARE(file.write(wire.constData(), 2), 2);
  QVERIFY(file.flush());
  QVERIFY(QMetaObject::invokeMethod(watcher, "fileChanged", Qt::DirectConnection, Q_ARG(QString, path)));
  QVERIFY(spy.isEmpty());

  QCOMPARE(file.write(wire.constData() + 2, wire.size() - 2), wire.size() - 2);
  file.close();
  QVERIFY(QMetaObject::invokeMethod(watcher, "fileChanged", Qt::DirectConnection, Q_ARG(QString, path)));
  QCOMPARE(lines(spy), QStringList({expected}));
  QVERIFY(QMetaObject::invokeMethod(watcher, "fileChanged", Qt::DirectConnection, Q_ARG(QString, path)));
  QCOMPARE(lines(spy), QStringList({expected}));
}

void FileTailTests::limitsOversizeRecords_data()
{
  QTest::addColumn<bool>("directory");
  QTest::newRow("single-file") << false;
  QTest::newRow("segmented") << true;
}

void FileTailTests::limitsOversizeRecords()
{
  QFETCH(bool, directory);
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("20261128120000.log"));
  writeFile(path, QStringLiteral("before\n"));
  FileTail tail(directory ? temp.path() : path);
  QSignalSpy spy(&tail, &FileTail::newLine);
  auto *watcher = tail.findChild<QFileSystemWatcher *>();
  QVERIFY(watcher);
  const auto notify = [&] {
    return QMetaObject::invokeMethod(watcher, "fileChanged", Qt::DirectConnection, Q_ARG(QString, path));
  };

  constexpr qsizetype limit = 512 * 1024;
  const QString head = QStringLiteral("INFO: ");
  const QString prefix = head + QString(limit - head.size() - 1, QLatin1Char('x'));
  writeFile(path, prefix + QStringLiteral("国") + QString(limit, QLatin1Char('y')), QIODevice::Append);
  QVERIFY(notify());
  QVERIFY(notify());
  QVERIFY(spy.isEmpty());

  writeFile(path, QStringLiteral("\n下一条\n"), QIODevice::Append);
  QVERIFY(notify());
  QCOMPARE(spy.size(), 2);
  QCOMPARE(spy.at(0).at(0).toString(), prefix + QStringLiteral(" [log line truncated]"));
  QCOMPARE(spy.at(1).at(0).toString(), QStringLiteral("下一条"));
  QVERIFY(notify());
  QCOMPARE(spy.size(), 2);

  spy.clear();
  const QString fullLine(limit, QLatin1Char('z'));
  QFile raw(path);
  QVERIFY(raw.open(QIODevice::Append));
  const auto wire = fullLine.toUtf8() + '\r';
  QCOMPARE(raw.write(wire), wire.size());
  QVERIFY(raw.flush());
  QVERIFY(notify());
  QVERIFY(spy.isEmpty());
  QCOMPARE(raw.write("\n\n", 2), 2);
  raw.close();
  QVERIFY(notify());
  QCOMPARE(lines(spy), QStringList({fullLine, QString()}));

  spy.clear();
  writeFile(path, QStringLiteral("unfinished"), QIODevice::Append);
  QVERIFY(notify());
  QVERIFY(spy.isEmpty());
  writeFile(path, QStringLiteral("replacement\n"));
  QVERIFY(notify());
  QCOMPARE(lines(spy), QStringList({QStringLiteral("replacement")}));
}

QTEST_GUILESS_MAIN(FileTailTests)
#include "FileTailTests.moc"
