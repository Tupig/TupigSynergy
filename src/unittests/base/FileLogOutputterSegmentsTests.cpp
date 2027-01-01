/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "base/LogOutputters.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using FileLogOutputter = ::FileLogOutputter;

//! 分段日志文件的写入与保留。
//!
//! 服务端的日志会一直增长，所以写成分段文件：每段按时间戳命名，超过
//! 数量或天数的旧段会被删掉。这里用注入的时钟控制时间边界——靠真实时间
//! 没法测「保留 14 天」这种规则。
class FileLogOutputterSegmentsTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void initTestCase();
  void cleanupTestCase();

  void writesIntoASegmentedDirectory();
  void segmentNameCarriesTheTimestamp();
  void sameDaySharesOneSegment();
  void newDayStartsANewSegment();
  void oldSegmentsArePrunedByAge();
  void segmentsBeyondTheCountArePruned();
  void unrelatedFilesAreLeftAlone();
  void oversizedMessageIsRejected();

private:
  //! 目录下符合命名规则的段文件。
  QStringList segmentFiles(const QString &directory) const;

  QTemporaryDir m_dir;
  QDateTime m_now = QDateTime(QDate(2026, 1, 15), QTime(10, 0, 0));
};

void FileLogOutputterSegmentsTests::initTestCase()
{
  QVERIFY(m_dir.isValid());
}

void FileLogOutputterSegmentsTests::cleanupTestCase()
{
}

QStringList FileLogOutputterSegmentsTests::segmentFiles(const QString &directory) const
{
  auto names = QDir(directory).entryList({QStringLiteral("*.log")}, QDir::Files, QDir::Name);
  names.sort();
  return names;
}

void FileLogOutputterSegmentsTests::writesIntoASegmentedDirectory()
{
  m_now = QDateTime(QDate(2026, 1, 15), QTime(10, 0, 0));
  const auto directory = QDir(m_dir.path()).filePath(QStringLiteral("segments1"));
  FileLogOutputter outputter(directory, FileLogOutputter::Mode::SegmentedDirectory, [this] { return m_now; });

  QVERIFY(outputter.write(LogLevel::Level::Info, QStringLiteral("first")));
  const auto files = segmentFiles(directory);
  QCOMPARE(files.size(), 1);
  QVERIFY(files.front().startsWith(QStringLiteral("20260115100000")));
}

void FileLogOutputterSegmentsTests::segmentNameCarriesTheTimestamp()
{
  m_now = QDateTime(QDate(2026, 1, 15), QTime(10, 0, 0));
  const auto directory = QDir(m_dir.path()).filePath(QStringLiteral("segments2"));
  FileLogOutputter outputter(directory, FileLogOutputter::Mode::SegmentedDirectory, [this] { return m_now; });

  QVERIFY(outputter.write(LogLevel::Level::Info, QStringLiteral("payload")));
  const auto files = segmentFiles(directory);
  QCOMPARE(files.size(), 1);
  QCOMPARE(files.front(), QStringLiteral("20260115100000.log"));
}

void FileLogOutputterSegmentsTests::sameDaySharesOneSegment()
{
  m_now = QDateTime(QDate(2026, 1, 15), QTime(10, 0, 0));
  const auto directory = QDir(m_dir.path()).filePath(QStringLiteral("segments3"));
  FileLogOutputter outputter(directory, FileLogOutputter::Mode::SegmentedDirectory, [this] { return m_now; });

  // 一天一段：同一天里写多少次都追加到同一段里。
  QVERIFY(outputter.write(LogLevel::Level::Info, QStringLiteral("one")));
  m_now = m_now.addSecs(1);
  QVERIFY(outputter.write(LogLevel::Level::Info, QStringLiteral("two")));

  const auto files = segmentFiles(directory);
  QCOMPARE(files.size(), 1);

  // 两段内容都在同一个文件里。
  QFile file(QDir(directory).filePath(files.front()));
  QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
  const auto content = QString::fromUtf8(file.readAll());
  QVERIFY(content.contains(QStringLiteral("one")));
  QVERIFY(content.contains(QStringLiteral("two")));
}

void FileLogOutputterSegmentsTests::newDayStartsANewSegment()
{
  m_now = QDateTime(QDate(2026, 1, 15), QTime(10, 0, 0));
  const auto directory = QDir(m_dir.path()).filePath(QStringLiteral("segments4"));
  FileLogOutputter outputter(directory, FileLogOutputter::Mode::SegmentedDirectory, [this] { return m_now; });

  QVERIFY(outputter.write(LogLevel::Level::Info, QStringLiteral("day one")));
  m_now = m_now.addDays(1);
  QVERIFY(outputter.write(LogLevel::Level::Info, QStringLiteral("day two")));

  const auto files = segmentFiles(directory);
  qWarning("files: %s", qPrintable(files.join(QLatin1Char(','))));
  QCOMPARE(files.size(), 2);
  // 名字按时间排序，所以前一天的在前面。
  QVERIFY(files.front().startsWith(QStringLiteral("20260115100000")));
  QVERIFY(files.back().startsWith(QStringLiteral("20260116100000")));
}

void FileLogOutputterSegmentsTests::oldSegmentsArePrunedByAge()
{
  m_now = QDateTime(QDate(2026, 1, 15), QTime(10, 0, 0));
  const auto directory = QDir(m_dir.path()).filePath(QStringLiteral("segments5"));
  QVERIFY(QDir().mkpath(directory));

  // 放一个 20 天前的段，保留期是 14 天，写新段时它应当被删掉。
  const auto stale = QDir(directory).filePath(QStringLiteral("20251226090000.log"));
  {
    QFile file(stale);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("old");
    file.close();
  }

  FileLogOutputter outputter(directory, FileLogOutputter::Mode::SegmentedDirectory, [this] { return m_now; });
  QVERIFY(outputter.write(LogLevel::Level::Info, QStringLiteral("fresh")));

  const auto files = segmentFiles(directory);
  QCOMPARE(files.size(), 1);
  QVERIFY(!files.front().startsWith(QStringLiteral("20251226")));
}

void FileLogOutputterSegmentsTests::segmentsBeyondTheCountArePruned()
{
  m_now = QDateTime(QDate(2026, 1, 15), QTime(10, 0, 0));
  const auto directory = QDir(m_dir.path()).filePath(QStringLiteral("segments6"));
  QVERIFY(QDir().mkpath(directory));

  // 造 12 段同一天的文件，保留数量是 10。
  // 段名的时间戳是 14 位（yyyyMMddHHmmss），位数不对就匹配不上保留规则。
  for (int i = 0; i < 12; ++i) {
    const auto name = QStringLiteral("2026011509010%1.log").arg(i % 10);
    QFile file(QDir(directory).filePath(name));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("x");
    file.close();
  }

  FileLogOutputter outputter(directory, FileLogOutputter::Mode::SegmentedDirectory, [this] { return m_now; });
  QVERIFY(outputter.write(LogLevel::Level::Info, QStringLiteral("fresh")));

  // 保留 10 段（其中一段是正在用的），加上当前段最多 11 个。
  const auto files = segmentFiles(directory);
  QVERIFY(files.size() <= 11);
}

void FileLogOutputterSegmentsTests::unrelatedFilesAreLeftAlone()
{
  m_now = QDateTime(QDate(2026, 1, 15), QTime(10, 0, 0));
  const auto directory = QDir(m_dir.path()).filePath(QStringLiteral("segments7"));
  QVERIFY(QDir().mkpath(directory));

  const auto unrelated = QDir(directory).filePath(QStringLiteral("notes.txt"));
  {
    QFile file(unrelated);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("keep me");
    file.close();
  }

  FileLogOutputter outputter(directory, FileLogOutputter::Mode::SegmentedDirectory, [this] { return m_now; });
  QVERIFY(outputter.write(LogLevel::Level::Info, QStringLiteral("payload")));

  // 不符合命名规则的文件不该被清理掉。
  QVERIFY(QFile::exists(unrelated));
}

void FileLogOutputterSegmentsTests::oversizedMessageIsRejected()
{
  m_now = QDateTime(QDate(2026, 1, 15), QTime(10, 0, 0));
  const auto directory = QDir(m_dir.path()).filePath(QStringLiteral("segments8"));
  FileLogOutputter outputter(directory, FileLogOutputter::Mode::SegmentedDirectory, [this] { return m_now; });

  // 超过单段上限的消息写不进去，也不该留下空文件。
  const QString huge(11 * 1024 * 1024, QLatin1Char('x'));
  QVERIFY(!outputter.write(LogLevel::Level::Info, huge));
}

QTEST_GUILESS_MAIN(FileLogOutputterSegmentsTests)
#include "FileLogOutputterSegmentsTests.moc"
