/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "CoreArgParserTests.h"

#include "CoreArgParser.h"
#include "common/Constants.h"

#include <QTest>

void CoreArgParserTests::rejectsMissingOrUnknownMode_data()
{
  QTest::addColumn<QStringList>("arguments");
  QTest::newRow("no-mode") << QStringList{QString::fromUtf8(kCoreBinName)};
  QTest::newRow("unknown-mode") << QStringList{QString::fromUtf8(kCoreBinName), QStringLiteral("relay")};
}

void CoreArgParserTests::rejectsMissingOrUnknownMode()
{
  QFETCH(QStringList, arguments);
  CoreArgParser parser(arguments);

  QVERIFY(!parser.parse());
  QVERIFY(!parser.clientMode());
  QVERIFY(!parser.serverMode());
}

void CoreArgParserTests::parsesSupportedModes_data()
{
  QTest::addColumn<QStringList>("arguments");
  QTest::addColumn<bool>("client");
  QTest::addColumn<bool>("server");

  QTest::newRow("server") << QStringList{QString::fromUtf8(kCoreBinName), QStringLiteral("server")} << false << true;
  QTest::newRow("client-case-insensitive")
      << QStringList{QString::fromUtf8(kCoreBinName), QStringLiteral("ClIeNt")} << true << false;
}

void CoreArgParserTests::parsesSupportedModes()
{
  QFETCH(QStringList, arguments);
  QFETCH(bool, client);
  QFETCH(bool, server);
  CoreArgParser parser(arguments);

  QVERIFY(parser.parse());
  QCOMPARE(parser.clientMode(), client);
  QCOMPARE(parser.serverMode(), server);
}

void CoreArgParserTests::newInstanceChangesOnlyLockPolicy()
{
  CoreArgParser parser({QString::fromUtf8(kCoreBinName), QStringLiteral("server"), QStringLiteral("--new-instance")});

  QVERIFY(parser.parse());
  QVERIFY(parser.serverMode());
  QVERIFY(!parser.clientMode());
  QVERIFY(!parser.singleInstanceOnly());
}

void CoreArgParserTests::helpAndVersionAreObservableWithoutMode()
{
  CoreArgParser help({QString::fromUtf8(kCoreBinName), QStringLiteral("--help")});
  QVERIFY(help.help());
  QVERIFY(!help.parse());
  QVERIFY(help.helpText().startsWith(QString::fromUtf8(kCoreBinName) + QStringLiteral(": ")));

  CoreArgParser version({QString::fromUtf8(kCoreBinName), QStringLiteral("--version")});
  QVERIFY(version.version());
  QVERIFY(!version.parse());
  QVERIFY(version.versionText().startsWith(QString::fromUtf8(kCoreBinName) + QStringLiteral(" v")));
}

void CoreArgParserTests::syntaxErrorsAreObservableWithoutParsingMode()
{
  CoreArgParser parser({QString::fromUtf8(kCoreBinName), QStringLiteral("--not-a-core-option")});

  QVERIFY(!parser.parse());
  QVERIFY(!parser.errorText().isEmpty());
  QVERIFY(!parser.clientMode());
  QVERIFY(!parser.serverMode());
}

#ifdef Q_OS_WIN
void CoreArgParserTests::serviceLaunchStateIsParserOnly()
{
  const QString launchId = QStringLiteral("123e4567-e89b-12d3-a456-426614174000");
  CoreArgParser byId(
      {QString::fromUtf8(kCoreBinName), QStringLiteral("server"), QStringLiteral("--service-launch-id"), launchId}
  );
  QVERIFY(byId.parse());
  QCOMPARE(byId.serviceLaunchId(), launchId);
  QVERIFY(byId.isServiceLaunch());

  CoreArgParser bySwitch({QString::fromUtf8(kCoreBinName), QStringLiteral("server"), QStringLiteral("--service-launch")}
  );
  QVERIFY(bySwitch.parse());
  QVERIFY(bySwitch.serviceLaunchId().isEmpty());
  QVERIFY(bySwitch.isServiceLaunch());
}
#endif

QTEST_MAIN(CoreArgParserTests)
