/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "ConfigReadTests.h"

#include "OptionTypes.h"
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
      "    left=alpha\n"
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
      "  switchDelay=500\n"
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
  QCOMPARE(options->at(kOptionScreenSwitchDelay), 500);
}

void ConfigReadTests::rejectsMissingEquals_data()
{
  QTest::addColumn<std::string>("text");
  QTest::addColumn<unsigned>("line");
  QTest::newRow("option") << std::string("section: options\n  switchDelay 500\nend\n") << 2u;
  QTest::newRow(
      "link"
  ) << std::string("section: screens\n  alpha:\n  beta:\nend\nsection: links\n  alpha:\n    right xbeta\nend\n")
    << 7u;
}

void ConfigReadTests::rejectsMissingEquals()
{
  QFETCH(std::string, text);
  QFETCH(unsigned, line);
  Config active(nullptr);
  std::istringstream valid(
      "section: screens\n  primary:\n  secondary:\nend\n"
      "section: links\n  primary:\n    left(0,100) = secondary(0,100)\nend\n"
      "section: options\n  switchDelay = 100\nend\n"
  );
  valid >> active;
  const auto before = active;

  std::istringstream invalid(text);
  ConfigReadContext context(invalid);
  try {
    active.read(context);
    QFAIL("Expected a missing equals sign to be rejected");
  } catch (const ServerConfigReadException &error) {
    const auto message = QString::fromStdString(error.what());
    QCOMPARE(context.getLineNumber(), line);
    QVERIFY2(message.contains(QStringLiteral("expected =")), qPrintable(message));
  }
  QCOMPARE(active, before);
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

QTEST_MAIN(ConfigReadTests)
