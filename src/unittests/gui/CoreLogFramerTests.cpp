/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "core/CoreLogFramer.h"

#include <QStringList>
#include <QtTest>

using synergy::gui::CoreLogFramer;

namespace {

//! 核心子进程输出按分隔符增量成帧，是 GUI 读取核心日志的唯一入口。
//!
//! 边界都在流式读取上：一条记录分多次到达、无终止符的尾部、超长记录
//! 防溢出、溢出后流仍可继续读。handler 收到的字符串按完整记录核对。
class CoreLogFramerTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void framesSingleTerminatedRecord();
  void framesMultipleRecordsInOneAppend();
  void assemblesRecordAcrossChunks();
  void emitsUnterminatedTailOnFinish();
  void carriageReturnIsStripped();
  void overflowIsReportedAndStreamRecovers();
  void resetClearsState();
};

//! 逐条喂字节并收集成帧记录与溢出通知。
struct Framed
{
  QStringList records;
  QList<qsizetype> overflows;

  bool feed(CoreLogFramer &framer, const QByteArray &bytes)
  {
    return framer.append(
        QByteArrayView(bytes), [this](const QString &record) { records.append(record); },
        [this](qsizetype limit) { overflows.append(limit); }
    );
  }
};

void CoreLogFramerTests::framesSingleTerminatedRecord()
{
  CoreLogFramer framer;
  Framed framed;
  QVERIFY(framed.feed(framer, "[2027-01-03] INFO main.cpp:1 hello\n"));
  QCOMPARE(framed.records.size(), 1);
  QCOMPARE(framed.records.at(0), QStringLiteral("[2027-01-03] INFO main.cpp:1 hello"));
  QVERIFY(!framer.isOverflowed());
}

void CoreLogFramerTests::framesMultipleRecordsInOneAppend()
{
  CoreLogFramer framer;
  Framed framed;
  QVERIFY(framed.feed(framer, "one\ntwo\nthree\n"));
  QCOMPARE(framed.records.size(), 3);
  QCOMPARE(framed.records.at(0), QStringLiteral("one"));
  QCOMPARE(framed.records.at(2), QStringLiteral("three"));
}

void CoreLogFramerTests::assemblesRecordAcrossChunks()
{
  CoreLogFramer framer;
  Framed framed;
  QVERIFY(framed.feed(framer, "hel"));
  QVERIFY(framed.records.isEmpty());
  QVERIFY(framed.feed(framer, "lo\nwor"));
  QCOMPARE(framed.records.size(), 1);
  QVERIFY(framed.feed(framer, "ld\n"));
  QCOMPARE(framed.records.size(), 2);
  QCOMPARE(framed.records.at(0), QStringLiteral("hello"));
  QCOMPARE(framed.records.at(1), QStringLiteral("world"));
}

void CoreLogFramerTests::emitsUnterminatedTailOnFinish()
{
  CoreLogFramer framer;
  Framed framed;
  QVERIFY(framed.feed(framer, "complete\npartial-tail"));
  QCOMPARE(framed.records.size(), 1);
  framer.finish(
      [&framed](const QString &record) { framed.records.append(record); },
      [&framed](qsizetype limit) { framed.overflows.append(limit); }
  );
  QCOMPARE(framed.records.size(), 2);
  QCOMPARE(framed.records.at(1), QStringLiteral("partial-tail"));
  // finish 可以安全地重复调用：第二次不再发任何东西。
  framer.finish([](const QString &) { QFAIL("finish must not emit twice"); }, [](qsizetype) {});
}

void CoreLogFramerTests::carriageReturnIsStripped()
{
  CoreLogFramer framer;
  Framed framed;
  QVERIFY(framed.feed(framer, "line\r\n"));
  QCOMPARE(framed.records.size(), 1);
  QCOMPARE(framed.records.at(0), QStringLiteral("line"));
}

void CoreLogFramerTests::overflowIsReportedAndStreamRecovers()
{
  CoreLogFramer framer(16);
  Framed framed;
  // 一条 20 字节的记录超过 16 字节上限：报告溢出且不交付这条记录。
  QVERIFY(!framed.feed(framer, "AAAAAAAAAAAAAAAAAAAAAAAA\n"));
  QCOMPARE(framed.overflows.size(), 1);
  QCOMPARE(framed.overflows.at(0), qsizetype(16));
  QVERIFY(framer.isOverflowed());
  QVERIFY(framed.records.isEmpty());
  // 溢出后的后续记录仍然正常成帧（流保持可读）。
  QVERIFY(framed.feed(framer, "after\n"));
  QCOMPARE(framed.records.size(), 1);
  QCOMPARE(framed.records.at(0), QStringLiteral("after"));
}

void CoreLogFramerTests::resetClearsState()
{
  CoreLogFramer framer(16);
  Framed framed;
  QVERIFY(!framed.feed(framer, "AAAAAAAAAAAAAAAAAAAAAAAA\n"));
  QVERIFY(framer.isOverflowed());
  framer.reset();
  QVERIFY(!framer.isOverflowed());
  Framed fresh;
  QVERIFY(fresh.feed(framer, "clean\n"));
  QCOMPARE(fresh.records.size(), 1);
  QCOMPARE(fresh.records.at(0), QStringLiteral("clean"));
}

} // namespace

QTEST_GUILESS_MAIN(CoreLogFramerTests)
#include "CoreLogFramerTests.moc"
