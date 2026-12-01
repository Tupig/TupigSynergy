/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "ConfigReadTests.h"

#include "arch/Arch.h"
#include "server/Config.h"
#include "synergy/protocol/ProtocolTypes.h"

#include <limits>
#include <sstream>
#include <string>

using namespace synergy::server;

void ConfigReadTests::initTestCase()
{
  static Arch arch;
  arch.init();
}

void ConfigReadTests::roundTripsListenAddress_data()
{
  QTest::addColumn<std::string>("address");
  QTest::addColumn<std::string>("hostname");
  QTest::addColumn<int>("port");
  QTest::newRow("ipv4-default") << std::string("127.0.0.1") << std::string("127.0.0.1")
                                << static_cast<int>(kDefaultPort);
  QTest::newRow("ipv6-default") << std::string("::1") << std::string("::1") << static_cast<int>(kDefaultPort);
  QTest::newRow("ipv4-custom") << std::string("127.0.0.1:24812") << std::string("127.0.0.1") << 24812;
  QTest::newRow("ipv6-custom") << std::string("[::1]:24812") << std::string("::1") << 24812;
  QTest::newRow("wildcard-default") << (":" + std::to_string(kDefaultPort)) << std::string()
                                    << static_cast<int>(kDefaultPort);
  QTest::newRow("wildcard-custom") << std::string(":24812") << std::string() << 24812;
  QTest::newRow("ephemeral") << std::string("127.0.0.1:0") << std::string("127.0.0.1") << 0;
}

void ConfigReadTests::roundTripsListenAddress()
{
  QFETCH(std::string, address);
  QFETCH(std::string, hostname);
  QFETCH(int, port);
  std::istringstream input("section: options\n  address = " + address + "\nend\n");
  Config original(nullptr);
  try {
    input >> original;
  } catch (const ServerConfigReadException &error) {
    QFAIL(error.what());
  }
  QVERIFY(original.getSynergyAddress().isValid());
  QCOMPARE(original.getSynergyAddress().getHostname(), hostname);
  QCOMPARE(original.getSynergyAddress().getPort(), port);

  std::stringstream saved;
  saved << original;
  Config reloaded(nullptr);
  try {
    saved >> reloaded;
  } catch (const ServerConfigReadException &error) {
    QFAIL(error.what());
  }
  QVERIFY(reloaded.getSynergyAddress().isValid());
  QCOMPARE(reloaded.getSynergyAddress().getHostname(), hostname);
  QCOMPARE(reloaded.getSynergyAddress().getPort(), port);
}

void ConfigReadTests::roundTripsSharingLayout()
{
  std::istringstream input(
      "section: screens\n"
      "  alpha:\n"
      "    halfDuplexCapsLock = true\n"
      "    halfDuplexNumLock = false\n"
      "    halfDuplexScrollLock = true\n"
      "    shift = ctrl\n"
      "    ctrl = shift\n"
      "    alt = altgr\n"
      "    altgr = meta\n"
      "    meta = super\n"
      "    super = alt\n"
      "    xtestIsXineramaUnaware = false\n"
      "    preserveFocus = true\n"
      "  beta:\n"
      "    ctrl = none\n"
      "end\n"
      "section: links\n"
      "  alpha:\n"
      "    right(0,25) = beta(75,100)\n"
      "  beta:\n"
      "    left = alpha\n"
      "end\n"
      "section: aliases\n"
      "  alpha:\n"
      "    alpha.local\n"
      "    old-alpha\n"
      "  beta:\n"
      "    beta.local\n"
      "end\n"
      "section: options\n"
      "  heartbeat = 1500\n"
      "  switchCorners = none +top-left +top-right +bottom-left +bottom-right\n"
      "  switchCornerSize = 8\n"
      "  switchDelay = 40\n"
      "  switchDoubleTap = 250\n"
      "  switchNeedsShift = true\n"
      "  switchNeedsControl = false\n"
      "  switchNeedsAlt = true\n"
      "  relativeMouseMoves = false\n"
      "  win32KeepForeground = true\n"
      "  defaultLockToScreenState = false\n"
      "  disableLockToScreen = false\n"
      "  clipboardSharing = true\n"
      "  clipboardSharingSize = 4096\n"
      "  keystroke(Control+F1) = switchToScreen(beta)\n"
      "end\n"
  );
  Config original(nullptr);
  try {
    input >> original;
  } catch (const ServerConfigReadException &error) {
    QFAIL(error.what());
  }

  std::stringstream saved;
  saved << original;
  Config reloaded(nullptr);
  try {
    saved >> reloaded;
  } catch (const ServerConfigReadException &error) {
    QFAIL(error.what());
  }

  QCOMPARE(original.getOptions("")->at(kOptionScreenSwitchCorners), s_allCornersMask);
  QCOMPARE(reloaded.getOptions("")->at(kOptionScreenSwitchCorners), s_allCornersMask);
  QCOMPARE(reloaded.getCanonicalName("alpha.local"), std::string("alpha"));
  QCOMPARE(reloaded.getCanonicalName("old-alpha"), std::string("alpha"));
  QCOMPARE(reloaded.getCanonicalName("beta.local"), std::string("beta"));
  float position = 0.0f;
  QCOMPARE(reloaded.getNeighbor("alpha", Direction::Right, 0.125f, &position), std::string("beta"));
  QCOMPARE(position, 0.875f);
  QCOMPARE(reloaded.getInputFilter()->format(""), original.getInputFilter()->format(""));
  QVERIFY(reloaded == original);
}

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

void ConfigReadTests::parsesGlobalCornerToggles()
{
  std::istringstream input("section: options\n  switchCorners = all -top-right -bottom-left\nend\n");
  Config config(nullptr);
  try {
    input >> config;
  } catch (const ServerConfigReadException &error) {
    QFAIL(error.what());
  }
  QCOMPARE(config.getOptions("")->at(kOptionScreenSwitchCorners), s_topLeftCornerMask | s_bottomRightCornerMask);
}

void ConfigReadTests::rejectsExtraGlobalCornerValues()
{
  std::istringstream input("section: options\n  switchCorners = none +top-left, bottom-right\nend\n");
  Config config(nullptr);
  QVERIFY_THROWS_EXCEPTION(ServerConfigReadException, input >> config);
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

void ConfigReadTests::skipsWhitespaceOnlyLines()
{
  std::istringstream input(
      " \t\r\n"
      "section: screens\r\n"
      "\t \r\n"
      "  alpha: \t# existing screen\r\n"
      "  # comment only\r\n"
      "end\r\n"
      " \t"
  );
  Config config(nullptr);
  ConfigReadContext context(input);
  try {
    config.read(context);
  } catch (const ServerConfigReadException &error) {
    QFAIL(error.what());
  }
  QVERIFY(config.isScreen("alpha"));
}

void ConfigReadTests::preservesErrorLineAfterWhitespace()
{
  std::istringstream input(" \t\n# comment\n\r\ngarbage\n");
  Config config(nullptr);
  ConfigReadContext context(input);
  try {
    config.read(context);
    QFAIL("Expected an error for data outside a section");
  } catch (const ServerConfigReadException &error) {
    QCOMPARE(context.getLineNumber(), 4u);
    QVERIFY(QString::fromStdString(error.what()).contains(QStringLiteral("line 4")));
  }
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

void ConfigReadTests::parseInt_data()
{
  QTest::addColumn<std::string>("value");
  QTest::addColumn<bool>("valid");
  QTest::newRow("min") << std::to_string((std::numeric_limits<OptionValue>::min)()) << true;
  QTest::newRow("max") << std::to_string((std::numeric_limits<OptionValue>::max)()) << true;
  QTest::newRow("plus") << std::string("+1") << true;
  QTest::newRow("minus") << std::string("-1") << true;
  QTest::newRow("leading-whitespace") << std::string(" 42") << true;
  QTest::newRow("trailing-whitespace") << std::string("42 ") << false;
  QTest::newRow("empty") << std::string() << false;
  QTest::newRow("no-digit") << std::string("+") << false;
  QTest::newRow("trailing") << std::string("12x") << false;
  QTest::newRow("nul") << std::string("12\0x", 4) << false;
  QTest::newRow("overflow") << std::to_string(static_cast<long long>((std::numeric_limits<OptionValue>::max)()) + 1)
                            << false;
  QTest::newRow("underflow") << std::to_string(static_cast<long long>((std::numeric_limits<OptionValue>::min)()) - 1)
                             << false;
  QTest::newRow("long-overflow") << std::string(64, '9') << false;
}

void ConfigReadTests::parseInt()
{
  QFETCH(std::string, value);
  QFETCH(bool, valid);
  std::istringstream input;
  ConfigReadContext context(input);
  try {
    const auto parsed = context.parseInt(value);
    QVERIFY(valid);
    QCOMPARE(parsed, static_cast<OptionValue>(std::stoll(value)));
  } catch (const ServerConfigReadException &) {
    QVERIFY(!valid);
  }
}

void ConfigReadTests::parseIntervalBoundaries_data()
{
  QTest::addColumn<ConfigReadContext::ArgList>("args");
  QTest::addColumn<bool>("valid");
  QTest::addColumn<Config::Interval>("expected");
  QTest::newRow("default") << ConfigReadContext::ArgList{} << true << Config::Interval{0.0f, 1.0f};
  QTest::newRow("fractional") << ConfigReadContext::ArgList{"0.5", "99.5"} << true << Config::Interval{0.005f, 0.995f};
  QTest::newRow("nan-start") << ConfigReadContext::ArgList{"nan", "50"} << false << Config::Interval{};
  QTest::newRow("nan-end") << ConfigReadContext::ArgList{"0", "nan"} << false << Config::Interval{};
  QTest::newRow("whitespace") << ConfigReadContext::ArgList{" ", "50"} << false << Config::Interval{};
  QTest::newRow("nul-start") << ConfigReadContext::ArgList{std::string("0\0x", 3), "50"} << false << Config::Interval{};
  QTest::newRow("nul-end") << ConfigReadContext::ArgList{"0", std::string("50\0x", 4)} << false << Config::Interval{};
}

void ConfigReadTests::parseIntervalBoundaries()
{
  QFETCH(ConfigReadContext::ArgList, args);
  QFETCH(bool, valid);
  QFETCH(Config::Interval, expected);
  std::istringstream input;
  ConfigReadContext context(input);
  try {
    const auto parsed = context.parseInterval(args);
    QVERIFY(valid);
    QCOMPARE(parsed, expected);
  } catch (const ServerConfigReadException &) {
    QVERIFY(!valid);
  }
}

void ConfigReadTests::rejectsReloadAndPreservesState_data()
{
  QTest::addColumn<std::string>("config");
  QTest::addColumn<unsigned>("line");
  QTest::addColumn<QString>("reason");
  QTest::newRow("outside-section") << std::string("garbage\n") << 1u << QStringLiteral("found data outside section");
  QTest::newRow("missing-section-name") << std::string("section:\n") << 1u << QStringLiteral("section name is missing");
  QTest::newRow("unknown-section") << std::string("section: unknown\nend\n") << 1u
                                   << QStringLiteral("unknown section name");
  QTest::newRow("invalid-screen") << std::string("section: screens\n  :\nend\n") << 2u
                                  << QStringLiteral("invalid screen name");
  QTest::newRow("duplicate-screen") << std::string("section: screens\n  alpha:\n  alpha:\nend\n") << 3u
                                    << QStringLiteral("duplicate screen name");
  QTest::newRow("screen-missing-equals") << std::string("section: screens\n  alpha:\n    shift ctrl\nend\n") << 3u
                                         << QStringLiteral("missing =");
  QTest::newRow("screen-unknown-option") << std::string("section: screens\n  alpha:\n    notAnOption = true\nend\n")
                                         << 3u << QStringLiteral("unknown argument");
  QTest::newRow(
      "link-unknown-side"
  ) << std::string("section: screens\n  alpha:\n  beta:\nend\nsection: links\n  alpha:\n    diagonal = beta\nend\n")
    << 7u << QStringLiteral("unknown side");
  QTest::newRow(
      "link-unknown-screen"
  ) << std::string("section: screens\n  alpha:\nend\nsection: links\n  alpha:\n    right = beta\nend\n")
    << 6u << QStringLiteral("unknown screen name");
  QTest::newRow("link-overlap") << std::string(
                                       "section: screens\n  alpha:\n  beta:\n  gamma:\nend\nsection: links\n  alpha:\n "
                                       "   right(0,60) = beta(0,60)\n    right(50,100) = gamma(50,100)\nend\n"
                                   )
                                << 9u << QStringLiteral("overlapping range");
  QTest::newRow("aliases-unexpected-end")
      << std::string("section: screens\n  alpha:\nend\nsection: aliases\n  alpha:\n    alpha-old\n") << 7u
      << QStringLiteral("unexpected end of aliases section");
  QTest::newRow(
      "alias-unknown-screen"
  ) << std::string("section: screens\n  alpha:\nend\nsection: aliases\n  beta:\n    beta-old\nend\n")
    << 5u << QStringLiteral("unknown screen name");
  QTest::newRow("alias-duplicate") << std::string(
                                          "section: screens\n  alpha:\n  beta:\nend\nsection: aliases\n  alpha:\n    "
                                          "shared\n  beta:\n    shared\nend\n"
                                      )
                                   << 9u << QStringLiteral("already used");
  QTest::newRow("option-invalid-bool") << std::string("section: options\n  clipboardSharing = maybe\nend\n") << 2u
                                       << QStringLiteral("invalid boolean argument");
  QTest::newRow("option-invalid-integer")
      << std::string("section: options\n  heartbeat = nope\nend\n") << 2u << QStringLiteral("invalid integer argument");
  QTest::newRow("option-invalid-corners") << std::string("section: options\n  switchCorners = none +middle\nend\n")
                                          << 2u << QStringLiteral("invalid argument");
  QTest::newRow("option-invalid-integer-secondary") << std::string("section: options\n  switchCornerSize = nope\nend\n")
                                                    << 2u << QStringLiteral("invalid integer argument");
  QTest::newRow("option-missing-equals") << std::string("section: options\n  switchDelay 500\nend\n") << 2u
                                         << QStringLiteral("expected =");
  QTest::newRow(
      "link-missing-equals"
  ) << std::string("section: screens\n  alpha:\n  beta:\nend\nsection: links\n  alpha:\n    right xbeta\nend\n")
    << 7u << QStringLiteral("expected =");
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

void ConfigReadTests::rejectsReloadAndPreservesState()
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

  std::istringstream replacement("section: screens\n  replacement:\nend\n");
  ConfigReadContext replacementContext(replacement);
  original.read(replacementContext);
  QVERIFY(original.isScreen("replacement"));
  QVERIFY(!original.isScreen("alpha"));
  QVERIFY(!original.isScreen("beta"));
  QVERIFY(original.getCanonicalName("beta-old").empty());
  QVERIFY(original.getOptions("")->empty());
  QVERIFY(!original.hasNeighbor("replacement", Direction::Right));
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
