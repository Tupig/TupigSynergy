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

void ConfigReadTests::rejectsInvalidNamesAndPreservesLayout_data()
{
  QTest::addColumn<std::string>("config");
  QTest::addColumn<unsigned>("line");
  QTest::addColumn<QString>("reason");
  QTest::newRow("screen-slash") << std::string("section: screens\n  bad/name:\nend\n") << 2u
                                << QStringLiteral("invalid screen name");
  QTest::newRow("screen-space") << std::string("section: screens\n  bad name:\nend\n") << 2u
                                << QStringLiteral("invalid screen name");
  QTest::newRow("alias-slash") << std::string(
                                      "section: screens\n  alpha:\nend\nsection: aliases\n  alpha:\n    bad/name\nend\n"
                                  )
                               << 6u << QStringLiteral("invalid screen alias");
  QTest::newRow("alias-space") << std::string(
                                      "section: screens\n  alpha:\nend\nsection: aliases\n  alpha:\n    bad name\nend\n"
                                  )
                               << 6u << QStringLiteral("invalid screen alias");
}

void ConfigReadTests::rejectsInvalidNamesAndPreservesLayout()
{
  QFETCH(std::string, config);
  QFETCH(unsigned, line);
  QFETCH(QString, reason);

  Config original(nullptr);
  std::istringstream valid(
      "section: screens\n  alpha:\n  beta:\nend\n"
      "section: links\n  alpha:\n    right = beta\nend\n"
      "section: aliases\n  beta:\n    beta-old\nend\n"
      "section: options\n  clipboardSharing = true\nend\n"
  );
  ConfigReadContext validContext(valid);
  original.read(validContext);
  const auto before = original;

  std::istringstream invalid(config);
  ConfigReadContext invalidContext(invalid);
  try {
    original.read(invalidContext);
    QFAIL("Expected invalid replacement configuration to fail");
  } catch (const ServerConfigReadException &error) {
    const auto message = QString::fromStdString(error.what());
    QCOMPARE(invalidContext.getLineNumber(), line);
    QVERIFY2(message.contains(QStringLiteral("line %1").arg(line)), qPrintable(message));
    QVERIFY2(message.contains(reason), qPrintable(message));
  }
  QCOMPARE(original, before);
  QVERIFY(original.isScreen("alpha"));
  QCOMPARE(original.getCanonicalName("beta-old"), std::string("beta"));
  QVERIFY(original.hasNeighbor("alpha", Direction::Right));
  QCOMPARE(original.getOptions("")->at(kOptionClipboardSharing), 1);
}

void ConfigReadTests::acceptsGuiScreenNames_data()
{
  QTest::addColumn<std::string>("name");
  QTest::addColumn<std::string>("alias");
  QTest::newRow("ascii-letters-digits") << std::string("Desk01") << std::string("Desk01-old");
  QTest::newRow("underscore-and-dash") << std::string("_desk-2") << std::string("desk_2-old");
  QTest::newRow("domain") << std::string("desk-2.local_3") << std::string("desk-2-alias");
  QTest::newRow("legacy-trailing-dot") << std::string("legacy.") << std::string("legacy-old");
  QTest::newRow("gui-punctuation") << std::string("-lab..host_") << std::string(".lab-old-");
  QTest::newRow("long-external-name") << std::string(256, 'x') << std::string("long-external-old");
}

void ConfigReadTests::acceptsGuiScreenNames()
{
  QFETCH(std::string, name);
  QFETCH(std::string, alias);
  std::istringstream input(
      "section: screens\n  " + name + ":\nend\nsection: aliases\n  " + name + ":\n    " + alias + "\nend\n"
  );
  Config config(nullptr);
  ConfigReadContext context(input);
  try {
    config.read(context);
  } catch (const ServerConfigReadException &error) {
    QFAIL(error.what());
  }
  QVERIFY(config.isScreen(name));
  QCOMPARE(config.getCanonicalName(alias), name);
}

QTEST_MAIN(ConfigReadTests)
