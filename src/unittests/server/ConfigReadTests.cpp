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

void ConfigReadTests::roundTripsHotkeyActions_data()
{
  QTest::addColumn<std::string>("rule");
  QTest::addColumn<std::string>("actionText");
  QTest::addColumn<unsigned>("pressActions");
  QTest::addColumn<unsigned>("releaseActions");
  auto add = [](const char *label, const char *condition, const char *action, const char *expected, unsigned press = 1,
                unsigned release = 0) {
    QTest::newRow(label) << (std::string(condition) + " = " + action) << std::string(expected) << press << release;
  };
  add("next-screen", "keystroke(F1)", "switchToNextScreen()", "switchToNextScreen()");
  add("next-screen-whitespace", "keystroke(F1)", "switchToNextScreen( \t )", "switchToNextScreen()");
  add("legacy-next-screen", "keystroke(F1)", "switchToNextScreen", "switchToNextScreen()");
  add("inactive-actions", "keystroke(F1)", "switchInDirection(right); switchInDirection(left)",
      "switchInDirection(left)", 1, 1);
  add("direction-up", "keystroke(F1)", "switchInDirection(up)", "switchInDirection(up)");
  add("direction-down", "keystroke(F1)", "switchInDirection(down)", "switchInDirection(down)");
  add("screen-alias", "connect(alpha.local)", "switchToScreen(beta.local)", "switchToScreen(beta)");
  add("any-screen-connected", "connect()", "switchToScreen()", "switchToScreen()");
  add("lock-on", "keystroke(F1)", "lockCursorToScreen(on)", "lockCursorToScreen(on)");
  add("lock-off", "keystroke(F1)", "lockCursorToScreen(off)", "lockCursorToScreen(off)");
  add("toggle-lock", "mousebutton(2)", "lockCursorToScreen(toggle)", "lockCursorToScreen(toggle)");
  add("restart", "keystroke(F1)", "restartServer(restart)", "restartServer(restart)");
  add("broadcast-targets", "keystroke(F1)", "keyboardBroadcast(on,beta.local:alpha)",
      "keyboardBroadcast(on,alpha:beta)");
  add("broadcast-off", "keystroke(F1)", "keyboardBroadcast(off)", "keyboardBroadcast(off)");
  add("broadcast-toggle", "keystroke(F1)", "keyboardBroadcast(toggle,*)", "keyboardBroadcast(toggle)");
  add("key-tap", "keystroke(F1)", "keystroke(F2,beta.local)", "keyUp(", 1, 1);
  add("key-down-up", "keystroke(F1)", "keyDown(F2); keyUp(F2)", "keyDown(", 1, 1);
  add("mouse-tap", "keystroke(F1)", "mousebutton(2)", "mouseUp(", 1, 1);
  add("mouse-down-up", "keystroke(F1)", "mouseDown(2); mouseUp(2)", "mouseDown(", 1, 1);
}

void ConfigReadTests::roundTripsHotkeyActions()
{
  QFETCH(std::string, rule);
  QFETCH(std::string, actionText);
  QFETCH(unsigned, pressActions);
  QFETCH(unsigned, releaseActions);
  std::istringstream input(
      "section: screens\n  alpha:\n  beta:\nend\n"
      "section: aliases\n  alpha:\n    alpha.local\n  beta:\n    beta.local\nend\n"
      "section: options\n  " +
      rule + "\nend\n"
  );
  Config first(nullptr);
  try {
    input >> first;
  } catch (const ServerConfigReadException &error) {
    QFAIL(error.what());
  }
  QCOMPARE(first.getInputFilter()->getNumRules(), 1u);
  auto &firstRule = first.getInputFilter()->getRule(0);
  QCOMPARE(firstRule.getNumActions(true), pressActions);
  QCOMPARE(firstRule.getNumActions(false), releaseActions);
  const auto formatted = firstRule.format();
  QVERIFY2(formatted.find(actionText) != std::string::npos, formatted.c_str());

  Config second(nullptr);
  std::stringstream saved;
  saved << first;
  try {
    saved >> second;
  } catch (const ServerConfigReadException &error) {
    QFAIL(error.what());
  }
  QCOMPARE(second.getInputFilter()->getNumRules(), 1u);
  QCOMPARE(second.getInputFilter()->getRule(0).format(), formatted);
}

void ConfigReadTests::rejectsMalformedActionLists_data()
{
  QTest::addColumn<std::string>("action");
  QTest::addColumn<QString>("reason");
  QTest::newRow("unexpected-argument") << std::string("switchToNextScreen(alpha)")
                                       << QStringLiteral("syntax for action");
  QTest::newRow("two-empty-arguments") << std::string("switchToNextScreen(,)") << QStringLiteral("syntax for action");
  QTest::newRow("unclosed-after-comma") << std::string("switchToNextScreen(,") << QStringLiteral("missing )");
  QTest::newRow("unknown-target") << std::string("switchToScreen(missing)") << QStringLiteral("unknown screen name");
  QTest::newRow("unknown-direction") << std::string("switchInDirection(diagonal)")
                                     << QStringLiteral("unknown direction");
  QTest::newRow("unknown-action") << std::string("unrecognized()") << QStringLiteral("unknown action argument");
}

void ConfigReadTests::rejectsMalformedActionLists()
{
  QFETCH(std::string, action);
  QFETCH(QString, reason);
  std::istringstream input("section: options\n  keystroke(F1) = " + action + "\nend\n");
  Config config(nullptr);
  QVERIFY(config.addScreen("existing"));
  try {
    input >> config;
    QFAIL("Expected malformed action to be rejected");
  } catch (const ServerConfigReadException &error) {
    const QString message = QString::fromUtf8(error.what());
    QVERIFY2(message.contains(QStringLiteral("line 2")) && message.contains(reason), qPrintable(message));
  }
  QVERIFY(config.isScreen("existing"));
  QCOMPARE(config.getInputFilter()->getNumRules(), 0u);
}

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

QTEST_MAIN(ConfigReadTests)
