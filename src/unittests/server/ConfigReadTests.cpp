/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "ConfigReadTests.h"

#include "server/Config.h"

#include <sstream>
#include <string>

using namespace synergy::server;

void ConfigReadTests::parsesScreensAndLinks()
{
  std::istringstream input(
      "section: screens\n"
      "  alpha:\n"
      "  beta:\n"
      "end\n"
      "\n"
      "section: links\n"
      "  alpha:\n"
      "    right = beta\n"
      "  beta:\n"
      "    left = alpha\n"
      "end\n"
  );

  Config config(nullptr);
  ConfigReadContext context(input);
  config.read(context);

  QVERIFY(config.isScreen("alpha"));
  QVERIFY(config.isScreen("beta"));

  QVERIFY(config.hasNeighbor("alpha", Direction::Right));
  float position = 0.0f;
  QCOMPARE(config.getNeighbor("alpha", Direction::Right, 0.5f, &position), std::string("beta"));
  QVERIFY(config.hasNeighbor("beta", Direction::Left));
  QVERIFY(!config.hasNeighbor("alpha", Direction::Left));
}

void ConfigReadTests::parsesGlobalOptions()
{
  std::istringstream input(
      "section: options\n"
      "  clipboardSharing = true\n"
      "end\n"
  );

  Config config(nullptr);
  ConfigReadContext context(input);
  config.read(context);

  const auto *options = config.getOptions("");
  QVERIFY(options != nullptr);
  const auto option = options->find(kOptionClipboardSharing);
  QVERIFY(option != options->end());
  QVERIFY(option->second != 0);
}

void ConfigReadTests::rejectsUnknownSectionWithLineNumber()
{
  std::istringstream input(
      "section: screens\n"
      "  alpha:\n"
      "end\n"
      "section: bogus\n"
      "end\n"
  );

  Config config(nullptr);
  ConfigReadContext context(input);

  bool threw = false;
  try {
    config.read(context);
  } catch (const ServerConfigReadException &e) {
    threw = true;
    const auto what = QString::fromStdString(e.what());
    QVERIFY2(what.contains(QStringLiteral("line 4")), qPrintable(what));
    QVERIFY2(what.contains(QStringLiteral("bogus")), qPrintable(what));
  }
  QVERIFY(threw);
}

void ConfigReadTests::rejectsDataOutsideSection()
{
  std::istringstream input("garbage\n");

  Config config(nullptr);
  ConfigReadContext context(input);

  bool threw = false;
  try {
    config.read(context);
  } catch (const ServerConfigReadException &e) {
    threw = true;
    const auto what = QString::fromStdString(e.what());
    QVERIFY2(what.contains(QStringLiteral("line 1")), qPrintable(what));
  }
  QVERIFY(threw);
}

void ConfigReadTests::roundTripsClipboardSharingSize_data()
{
  QTest::addColumn<int>("size");
  QTest::newRow("zero") << 0;
  QTest::newRow("one") << 1;
  QTest::newRow("4096") << 4096;
}

void ConfigReadTests::roundTripsClipboardSharingSize()
{
  QFETCH(int, size);
  std::istringstream input(
      "section: options\n  clipboardSharingSize = " + std::to_string(size) +
      "\n  defaultLockToScreenState = true\n  disableLockToScreen = false\nend\n"
  );
  Config first(nullptr);
  ConfigReadContext readFirst(input);
  first.read(readFirst);
  const auto *options = first.getOptions("");
  QVERIFY(options != nullptr);
  QCOMPARE(options->at(kOptionClipboardSharingSize), size);

  std::ostringstream serialized;
  serialized << first;
  const auto output = serialized.str();
  QVERIFY2(
      output.find("clipboardSharingSize = " + std::to_string(size)) != std::string::npos,
      qPrintable(QString::fromStdString(output))
  );
  QVERIFY2(
      output.find("defaultLockToScreenState = true") != std::string::npos, qPrintable(QString::fromStdString(output))
  );
  QVERIFY2(output.find("disableLockToScreen = false") != std::string::npos, qPrintable(QString::fromStdString(output)));

  std::istringstream reparsed(output);
  Config second(nullptr);
  ConfigReadContext readSecond(reparsed);
  second.read(readSecond);
  const auto *readback = second.getOptions("");
  QVERIFY(readback != nullptr);
  QCOMPARE(readback->at(kOptionClipboardSharingSize), size);
  QCOMPARE(readback->at(kOptionDefaultLockToScreenState), 1);
  QCOMPARE(readback->at(kOptionDisableLockToScreen), 0);
}

QTEST_MAIN(ConfigReadTests)
