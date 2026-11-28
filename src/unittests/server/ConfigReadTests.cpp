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

QTEST_MAIN(ConfigReadTests)
