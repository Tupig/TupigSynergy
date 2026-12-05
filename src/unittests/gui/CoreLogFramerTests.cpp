/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "gui/core/CoreLogFramer.h"

#include <QTest>

namespace {
struct Capture
{
  QStringList records;
  int overflows = 0;
  qsizetype limit = 0;

  synergy::gui::CoreLogFramer::RecordHandler onRecord()
  {
    return [this](const QString &record) { records.append(record); };
  }

  synergy::gui::CoreLogFramer::OverflowHandler onOverflow()
  {
    return [this](const qsizetype value) {
      ++overflows;
      limit = value;
    };
  }

  bool append(synergy::gui::CoreLogFramer &framer, const QByteArray &bytes)
  {
    return framer.append(QByteArrayView(bytes), onRecord(), onOverflow());
  }

  void finish(synergy::gui::CoreLogFramer &framer)
  {
    framer.finish(onRecord(), onOverflow());
  }
};
} // namespace

class CoreLogFramerTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void splitUtf8ScalarsRemainOneRecord();
  void crLfAndRepeatedDelimiters();
  void bomMalformedBytesAndRecovery();
  void unterminatedTailsFinishOnceAndReset();
  void overflowDiscardsOneRecordAndRecovers();
  void streamsHaveIndependentState();
};

void CoreLogFramerTests::splitUtf8ScalarsRemainOneRecord()
{
  synergy::gui::CoreLogFramer framer;
  Capture capture;
  const auto text = QStringLiteral("R3-中😀");
  const auto bytes = text.toUtf8();
  const auto firstChineseByte = QStringLiteral("R3-").toUtf8().size();

  QVERIFY(capture.append(framer, bytes.left(firstChineseByte + 1)));
  QVERIFY(capture.records.isEmpty());
  QVERIFY(capture.append(framer, bytes.mid(firstChineseByte + 1, bytes.size() - firstChineseByte - 1) + "\n"));
  QCOMPARE(capture.records, QStringList{text});
  QCOMPARE(capture.overflows, 0);
}

void CoreLogFramerTests::crLfAndRepeatedDelimiters()
{
  synergy::gui::CoreLogFramer framer;
  Capture capture;
  QVERIFY(capture.append(framer, QByteArray("first\r")));
  QVERIFY(capture.records.isEmpty());
  QVERIFY(capture.append(framer, QByteArray("\n\n \rsecond\r")));
  QCOMPARE(capture.records, (QStringList{QStringLiteral("first"), QStringLiteral(" ")}));
  QVERIFY(capture.append(framer, QByteArray("\nthird\r\n")));
  QCOMPARE(
      capture.records,
      (QStringList{QStringLiteral("first"), QStringLiteral(" "), QStringLiteral("second"), QStringLiteral("third")})
  );
}

void CoreLogFramerTests::bomMalformedBytesAndRecovery()
{
  synergy::gui::CoreLogFramer framer;
  Capture capture;
  QVERIFY(capture.append(framer, QByteArray::fromHex("EF")));
  QVERIFY(capture.append(framer, QByteArray::fromHex("BB")));
  QVERIFY(capture.append(framer, QByteArray::fromHex("BF") + QByteArray("x\n")));
  QVERIFY(capture.append(framer, QByteArray::fromHex("EFBBBF") + QByteArray("y\n")));
  QVERIFY(capture.append(framer, QByteArray::fromHex("FF") + QByteArray("bad\nvalid\n")));
  QCOMPARE(capture.records.size(), 4);
  QCOMPARE(capture.records.at(0), QStringLiteral("x"));
  QCOMPARE(capture.records.at(1), QStringLiteral("﻿y"));
  QCOMPARE(capture.records.at(2), QString::fromUtf8(QByteArray::fromHex("FF") + QByteArray("bad")));
  QCOMPARE(capture.records.at(3), QStringLiteral("valid"));
}

void CoreLogFramerTests::unterminatedTailsFinishOnceAndReset()
{
  synergy::gui::CoreLogFramer framer;
  Capture capture;
  QVERIFY(capture.append(framer, QByteArray("tail\r")));
  capture.finish(framer);
  capture.finish(framer);
  QCOMPARE(capture.records, QStringList{QStringLiteral("tail")});

  framer.reset();
  QVERIFY(capture.append(framer, QByteArray("next\n")));
  QCOMPARE(capture.records, (QStringList{QStringLiteral("tail"), QStringLiteral("next")}));
}

void CoreLogFramerTests::overflowDiscardsOneRecordAndRecovers()
{
  synergy::gui::CoreLogFramer framer(4);
  Capture capture;
  QVERIFY(capture.append(framer, QByteArray("four")));
  QVERIFY(capture.append(framer, QByteArray("\n")));
  QCOMPARE(capture.records, QStringList{QStringLiteral("four")});

  QVERIFY(!capture.append(framer, QByteArray("12345")));
  QCOMPARE(capture.overflows, 1);
  QCOMPARE(capture.limit, qsizetype(4));
  QVERIFY(capture.records.size() == 1);
  QVERIFY(capture.append(framer, QByteArray("\nmore\n")));
  QCOMPARE(capture.overflows, 1);
  QCOMPARE(capture.records, (QStringList{QStringLiteral("four"), QStringLiteral("more")}));

  framer.reset();
  QVERIFY(capture.append(framer, QByteArray("ok\n")));
  QCOMPARE(capture.records.back(), QStringLiteral("ok"));
}

void CoreLogFramerTests::streamsHaveIndependentState()
{
  synergy::gui::CoreLogFramer stdoutFramer;
  synergy::gui::CoreLogFramer stderrFramer;
  Capture output;
  Capture error;
  QVERIFY(output.append(stdoutFramer, QByteArray("left")));
  QVERIFY(error.append(stderrFramer, QByteArray("right")));
  QVERIFY(output.records.isEmpty());
  QVERIFY(error.records.isEmpty());
  output.finish(stdoutFramer);
  error.finish(stderrFramer);
  QCOMPARE(output.records, QStringList{QStringLiteral("left")});
  QCOMPARE(error.records, QStringList{QStringLiteral("right")});
}

QTEST_GUILESS_MAIN(CoreLogFramerTests)
#include "CoreLogFramerTests.moc"
