/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-FileCopyrightText: (C) 2014 - 2016 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "UnicodeTests.h"

#include "base/Unicode.h"

void UnicodeTests::initTestCase()
{
  m_log.setFilter(LogLevel::Level::Verbose);
}

void UnicodeTests::UTF16ToUTF8()
{
  bool errors;
  auto result = Unicode::UTF16ToUTF8(std::string("h\0e\0l\0l\0o\0", 10), &errors);

  QVERIFY(!errors);
  QCOMPARE(result.c_str(), "hello");
}

void UnicodeTests::utf8Validity_data()
{
  QTest::addColumn<QByteArray>("input");
  QTest::addColumn<bool>("valid");
  QTest::newRow("empty") << QByteArray() << true;
  QTest::newRow("ascii") << QByteArray("hello") << true;
  QTest::newRow("chinese") << QByteArray("\xe4\xb8\x96\xe7\x95\x8c") << true;
  QTest::newRow("supplementary") << QByteArray("\xf0\x9f\x98\x80") << true;
  QTest::newRow("truncated") << QByteArray("\xe4\xb8") << false;
  QTest::newRow("overlong") << QByteArray("\xc0\xaf") << false;
  QTest::newRow("surrogate") << QByteArray("\xed\xa0\x80") << false;
}

void UnicodeTests::utf8Validity()
{
  QFETCH(QByteArray, input);
  QFETCH(bool, valid);
  QCOMPARE(Unicode::isUTF8(input.toStdString()), valid);
}

void UnicodeTests::utf8RoundTrips_data()
{
  QTest::addColumn<QByteArray>("utf8");
  QTest::newRow("empty") << QByteArray();
  QTest::newRow("ascii") << QByteArray("hello");
  QTest::newRow("chinese") << QByteArray("\xe4\xb8\x96\xe7\x95\x8c");
  QTest::newRow("supplementary") << QByteArray("\xf0\x9f\x98\x80");
}

void UnicodeTests::utf8RoundTrips()
{
  QFETCH(QByteArray, utf8);
  bool errors = true;
  const auto source = utf8.toStdString();
  const auto utf16 = Unicode::UTF8ToUTF16(source, &errors);
  QVERIFY(!errors);
  QCOMPARE(Unicode::UTF16ToUTF8(utf16, &errors), source);
  QVERIFY(!errors);
}

void UnicodeTests::utf16BomAndEndian_data()
{
  QTest::addColumn<std::string>("input");
  QTest::addColumn<std::string>("expected");
  const std::string text = "\xe4\xb8\x96\xf0\x9f\x98\x80";
  QTest::newRow("little-endian") << std::string("\xff\xfe\x16\x4e\x3d\xd8\x00\xde", 8) << text;
  QTest::newRow("big-endian") << std::string("\xfe\xff\x4e\x16\xd8\x3d\xde\x00", 8) << text;
}

void UnicodeTests::utf16BomAndEndian()
{
  QFETCH(std::string, input);
  QFETCH(std::string, expected);
  bool errors = true;
  QCOMPARE(Unicode::UTF16ToUTF8(input, &errors), expected);
  QVERIFY(!errors);
}

void UnicodeTests::ucs2RoundTrips_data()
{
  QTest::addColumn<QByteArray>("utf8");
  QTest::newRow("ascii") << QByteArray("A");
  QTest::newRow("accent") << QByteArray("\xc3\xa9");
  QTest::newRow("chinese") << QByteArray("\xe4\xb8\x96");
}

void UnicodeTests::ucs2RoundTrips()
{
  QFETCH(QByteArray, utf8);
  bool errors = true;
  const auto source = utf8.toStdString();
  const auto ucs2 = Unicode::UTF8ToUCS2(source, &errors);
  QVERIFY(!errors);
  QCOMPARE(Unicode::UCS2ToUTF8(ucs2, &errors), source);
  QVERIFY(!errors);
}

void UnicodeTests::ucs2BomAndReplacement()
{
  bool errors = false;
  const std::string little("\xff\xfe\x41\x00\xe9\x00", 6);
  QCOMPARE(Unicode::UCS2ToUTF8(little, &errors), std::string("A\xc3\xa9"));
  QVERIFY(!errors);
  const std::string big("\xfe\xff\x00\x41\x00\xe9", 6);
  QCOMPARE(Unicode::UCS2ToUTF8(big, &errors), std::string("A\xc3\xa9"));
  const auto supplementary = Unicode::UTF8ToUCS2("\xf0\x9f\x98\x80", &errors);
  QVERIFY(errors);
  QCOMPARE(Unicode::UCS2ToUTF8(supplementary), std::string("\xef\xbf\xbd"));
}

void UnicodeTests::malformedUtf16_data()
{
  QTest::addColumn<std::string>("input");
  QTest::newRow("lone-high") << std::string("\x00\xd8", 2);
  QTest::newRow("lone-low") << std::string("\x00\xde", 2);
  QTest::newRow("bad-pair") << std::string("\x00\xd8\x00\x00", 4);
  QTest::newRow("low-then-ascii-with-bom") << std::string("\xff\xfe\x00\xde\x41\x00", 6);
}

void UnicodeTests::malformedUtf16()
{
  QFETCH(std::string, input);
  bool errors = false;
  const auto output = Unicode::UTF16ToUTF8(input, &errors);
  QVERIFY(errors);
  QVERIFY(Unicode::isUTF8(output));
}

QTEST_MAIN(UnicodeTests)
