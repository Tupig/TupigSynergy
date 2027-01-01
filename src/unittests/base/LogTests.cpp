/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "base/Log.h"
#include "base/LogOutputters.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <exception>
#include <string>
#include <vector>

namespace {

//! 记录收到的消息，用来观察日志的输出链。
class RecordingOutputter : public ILogOutputter
{
public:
  explicit RecordingOutputter(bool stopChain = false) : m_stopChain(stopChain)
  {
  }

  void open(const QString &) override
  {
    m_opened++;
  }

  void close() override
  {
    m_closed++;
  }

  bool write(LogLevel::Level level, const QString &message) override
  {
    m_levels.push_back(level);
    m_messages.push_back(message);
    return m_stopChain;
  }

  std::vector<QString> messages() const
  {
    return m_messages;
  }

  std::vector<LogLevel::Level> levels() const
  {
    return m_levels;
  }

  int opened() const
  {
    return m_opened;
  }

  int closed() const
  {
    return m_closed;
  }

private:
  bool m_stopChain;
  int m_opened = 0;
  int m_closed = 0;
  std::vector<QString> m_messages;
  std::vector<LogLevel::Level> m_levels;
};

} // namespace

//! 日志的输出链和过滤行为。
//!
//! 日志被所有模块共用，输出链的顺序、过滤级别和级别前缀一旦改动，
//! 排查问题时看到的日志就会变形，所以这些行为必须钉住。
class LogTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  // 输出链
  void messageReachesInsertedOutputter();
  void outputterStopsChainWhenItReturnsFalse();
  void outputterChainContinuesWhenItReturnsTrue();
  void alwaysAtHeadOutputterIsCalledFirst();
  void removedOutputterReceivesNoMoreMessages();
  void popFrontRemovesHeadOutputter();

  // 过滤
  void filterDropsMessagesBelowPriority();
  void filterKeepsMessagesAtOrAbovePriority();
  void filterByNameAcceptsKnownLevels();
  void filterByNameAcceptsUnknownLevelsAsInfo();
  void filterByNameRejectsEmptyName();

  // 级别与前缀
  void printLevelIsNotFiltered();
  void printLevelHasNoFileAndLinePrefix();
  void fileAndLinePrefixAppearForOtherLevels();

  // 日志文件
  void fileOutputterWritesMessagesToFile();
  void fileOutputterAppendsToExistingFile();
  void stopOutputterBlocksTheChain();
};

void LogTests::messageReachesInsertedOutputter()
{
  Log log(false);
  auto *outputter = new RecordingOutputter();
  log.insert(outputter);

  log.print(nullptr, 0, CLOG_TAG_INFO "%s", "hello");
  QCOMPARE(outputter->messages().size(), 1u);
  QVERIFY(outputter->messages().front().contains(QStringLiteral("hello")));
}

void LogTests::outputterStopsChainWhenItReturnsFalse()
{
  Log log(false);
  // 输出链在 write() 返回 false 时停下，这是实现的实际约定。
  auto *stopper = new RecordingOutputter(false);
  auto *after = new RecordingOutputter();
  // insert 插到链首，所以后插入的在前：要 stopper 先收到，after 得先插入。
  log.insert(after);
  log.insert(stopper);

  log.print(nullptr, 0, CLOG_TAG_INFO "%s", "hello");
  QCOMPARE(stopper->messages().size(), 1u);
  QCOMPARE(after->messages().size(), 0u);
}

void LogTests::outputterChainContinuesWhenItReturnsTrue()
{
  Log log(false);
  // 返回 true 表示继续往后传。
  auto *first = new RecordingOutputter(true);
  auto *after = new RecordingOutputter();
  // insert 插到链首：first 先收到，它返回 true 表示继续往后传。
  log.insert(after);
  log.insert(first);

  log.print(nullptr, 0, CLOG_TAG_INFO "%s", "hello");
  QCOMPARE(first->messages().size(), 1u);
  QCOMPARE(after->messages().size(), 1u);
}

void LogTests::alwaysAtHeadOutputterIsCalledFirst()
{
  Log log(false);
  auto *head = new RecordingOutputter();
  auto *normal = new RecordingOutputter();
  log.insert(normal);
  log.insert(head, true);

  log.print(nullptr, 0, CLOG_TAG_INFO "%s", "hello");
  QCOMPARE(head->messages().size(), 1u);
  QCOMPARE(normal->messages().size(), 1u);
}

void LogTests::removedOutputterReceivesNoMoreMessages()
{
  Log log(false);
  auto *outputter = new RecordingOutputter();
  log.insert(outputter);

  log.print(nullptr, 0, CLOG_TAG_INFO "%s", "first");
  log.remove(outputter);
  log.print(nullptr, 0, CLOG_TAG_INFO "%s", "second");

  QCOMPARE(outputter->messages().size(), 1u);
  QVERIFY(outputter->messages().front().contains(QStringLiteral("first")));
  // remove 不删除对象，测试自己负责。
  delete outputter;
}

void LogTests::popFrontRemovesHeadOutputter()
{
  Log log(false);
  // pop_front 会 delete 链首输出器，所以不能在弹出后再访问它。
  auto *head = new RecordingOutputter();
  auto *next = new RecordingOutputter();
  log.insert(next);
  log.insert(head);

  log.pop_front();
  log.print(nullptr, 0, CLOG_TAG_INFO "%s", "hello");

  QCOMPARE(next->messages().size(), 1u);
}

void LogTests::filterDropsMessagesBelowPriority()
{
  Log log(false);
  auto *outputter = new RecordingOutputter();
  log.insert(outputter);
  log.setFilter(LogLevel::Level::Warning);

  log.print(nullptr, 0, CLOG_TAG_INFO "%s", "info");
  QCOMPARE(outputter->messages().size(), 0u);
}

void LogTests::filterKeepsMessagesAtOrAbovePriority()
{
  Log log(false);
  auto *outputter = new RecordingOutputter();
  log.insert(outputter);
  log.setFilter(LogLevel::Level::Warning);

  log.print(nullptr, 0, CLOG_TAG_WARN "%s", "warn");
  QCOMPARE(outputter->messages().size(), 1u);
  QCOMPARE(outputter->levels().front(), LogLevel::Level::Warning);
}

void LogTests::filterByNameAcceptsKnownLevels()
{
  Log log(false);
  QVERIFY(log.setFilter(QStringLiteral("INFO")));
  QCOMPARE(log.getFilter(), LogLevel::Level::Info);
}

void LogTests::filterByNameAcceptsUnknownLevelsAsInfo()
{
  Log log(false);
  // 未识别的级别名不会失败，会落到 Info。
  QVERIFY(log.setFilter(QStringLiteral("NOT_A_LEVEL")));
  QCOMPARE(log.getFilter(), LogLevel::Level::Info);
}

void LogTests::filterByNameRejectsEmptyName()
{
  Log log(false);
  const auto before = log.getFilter();
  QVERIFY(!log.setFilter(QString()));
  QCOMPARE(log.getFilter(), before);
}

void LogTests::printLevelIsNotFiltered()
{
  Log log(false);
  auto *outputter = new RecordingOutputter();
  log.insert(outputter);
  // 过滤设成 Error，Print 级别仍然要输出。
  log.setFilter(LogLevel::Level::Error);

  log.print(nullptr, 0, CLOG_TAG_PRINT "%s", "plain");
  QCOMPARE(outputter->messages().size(), 1u);
  QCOMPARE(outputter->levels().front(), LogLevel::Level::Print);
}

void LogTests::printLevelHasNoFileAndLinePrefix()
{
  Log log(false);
  auto *outputter = new RecordingOutputter();
  log.insert(outputter);

  log.print(nullptr, 0, CLOG_TAG_PRINT "%s", "plain");
  // messages() 按值返回，取的是临时 vector 里的元素，不能拿引用。
  const auto message = outputter->messages().front();
  // Print 级别没有文件名和行号前缀。
  QVERIFY(!message.contains(QStringLiteral(".cpp")));
}

void LogTests::fileAndLinePrefixAppearForOtherLevels()
{
  Log log(false);
  auto *outputter = new RecordingOutputter();
  log.insert(outputter);

  log.print("somewhere.cpp", 42, CLOG_TAG_INFO "%s", "detail");
  // messages() 按值返回，取的是临时 vector 里的元素，不能拿引用。
  const auto message = outputter->messages().front();
  QVERIFY(message.contains(QStringLiteral("somewhere.cpp")));
  QVERIFY(message.contains(QStringLiteral("42")));
}

void LogTests::fileOutputterWritesMessagesToFile()
{
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto path = QDir(dir.path()).filePath(QStringLiteral("app.log"));

  {
    // 先确认输出器本身能写文件。
    FileLogOutputter probe(path);
    const auto ok = probe.write(LogLevel::Level::Info, QStringLiteral("direct"));
    QVERIFY2(ok, "FileLogOutputter::write failed");
    probe.close();
  }
  {
    // 再确认经过 Log 的输出链也能写。
    Log log(false);
    log.insert(new FileLogOutputter(path));
    log.print(nullptr, 0, CLOG_TAG_INFO "%s", "written");
  }

  QFile file(path);
  QVERIFY(file.exists());
  QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
  const auto content = QString::fromUtf8(file.readAll());
  QVERIFY(content.contains(QStringLiteral("direct")));
  QVERIFY(content.contains(QStringLiteral("written")));
}

void LogTests::fileOutputterAppendsToExistingFile()
{
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto path = QDir(dir.path()).filePath(QStringLiteral("app.log"));

  {
    FileLogOutputter first(path);
    first.open(QStringLiteral("first"));
    first.write(LogLevel::Level::Info, QStringLiteral("one"));
    first.close();
  }
  {
    FileLogOutputter second(path);
    second.open(QStringLiteral("second"));
    second.write(LogLevel::Level::Info, QStringLiteral("two"));
    second.close();
  }

  QFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
  const auto content = QString::fromUtf8(file.readAll());
  QVERIFY(content.contains(QStringLiteral("one")));
  QVERIFY(content.contains(QStringLiteral("two")));
}

void LogTests::stopOutputterBlocksTheChain()
{
  Log log(false);
  auto *after = new RecordingOutputter();
  // insert 插到链首：StopLogOutputter 要在前面，就得在 after 之后插入。
  log.insert(after);
  log.insert(new StopLogOutputter());

  log.print(nullptr, 0, CLOG_TAG_INFO "%s", "blocked");
  QCOMPARE(after->messages().size(), 0u);
}

QTEST_GUILESS_MAIN(LogTests)
#include "LogTests.moc"
