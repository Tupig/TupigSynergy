/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "base/String.h"

#include <QTest>

#include <string>
#include <vector>

using synergy::string::CaselessCmp;
using synergy::string::convertLinefeedsFromLf;
using synergy::string::convertLinefeedsToLf;
using synergy::string::format;
using synergy::string::sprintf;

//! base/String 的行为。
//!
//! 这几个函数是全项目共用的底层工具，改动会影响日志、配置和 IPC 的文本处理，
//! 边界行为必须钉住。
class StringTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  // convertLinefeedsToLf
  void linefeedsToLfCollapsesCrlfPairs();
  void linefeedsToLfConvertsLoneCarriageReturn();
  void linefeedsToLfKeepsExistingLf();
  void linefeedsToLfHandlesEmptyInput();
  void linefeedsToLfHandlesTrailingCarriageReturn();

  // convertLinefeedsFromLf
  void linefeedsFromLfExpandsEveryLf();
  void linefeedsFromLfAcceptsAnyTerminator();
  void linefeedsFromLfHandlesEmptyInput();
  void linefeedsFromLfHandlesEmptyTerminator();

  // format
  void formatSubstitutesPositionalArguments();
  void formatKeepsLiteralPercent();
  void formatHandlesRepeatedIndexes();
  void formatLeavesInvalidPlaceholdersAlone();
  void formatHandlesTrailingPercent();

  // sprintf
  void sprintfFormatsLikePrintf();
  void sprintfExpandsLongResults();

  // CaselessCmp
  void caselessLessIgnoresCase();
  void caselessEqualIgnoresCase();
  void caselessCmpComparesSingleCharacters();
  void caselessOperatorMatchesLess();
  void caselessComparesDifferentLengths();
};

void StringTests::linefeedsToLfCollapsesCrlfPairs()
{
  QCOMPARE(convertLinefeedsToLf("a\r\nb"), std::string("a\nb"));
  QCOMPARE(convertLinefeedsToLf("\r\n"), std::string("\n"));
}

void StringTests::linefeedsToLfConvertsLoneCarriageReturn()
{
  QCOMPARE(convertLinefeedsToLf("a\rb"), std::string("a\nb"));
  QCOMPARE(convertLinefeedsToLf("\r"), std::string("\n"));
}

void StringTests::linefeedsToLfKeepsExistingLf()
{
  QCOMPARE(convertLinefeedsToLf("a\nb"), std::string("a\nb"));
}

void StringTests::linefeedsToLfHandlesEmptyInput()
{
  QCOMPARE(convertLinefeedsToLf(""), std::string(""));
}

void StringTests::linefeedsToLfHandlesTrailingCarriageReturn()
{
  // 结尾的 CR 没有配对的 LF，按单独一个 CR 处理。
  QCOMPARE(convertLinefeedsToLf("a\r"), std::string("a\n"));
  QCOMPARE(convertLinefeedsToLf("a\r\r\n"), std::string("a\n\n"));
}

void StringTests::linefeedsFromLfExpandsEveryLf()
{
  QCOMPARE(convertLinefeedsFromLf("a\nb", "\r\n"), std::string("a\r\nb"));
  QCOMPARE(convertLinefeedsFromLf("\n", "\r\n"), std::string("\r\n"));
}

void StringTests::linefeedsFromLfAcceptsAnyTerminator()
{
  QCOMPARE(convertLinefeedsFromLf("a\nb", "\r"), std::string("a\rb"));
  QCOMPARE(convertLinefeedsFromLf("a\nb", ""), std::string("ab"));
}

void StringTests::linefeedsFromLfHandlesEmptyInput()
{
  QCOMPARE(convertLinefeedsFromLf("", "\r\n"), std::string(""));
}

void StringTests::linefeedsFromLfHandlesEmptyTerminator()
{
  QCOMPARE(convertLinefeedsFromLf("a\nb", ""), std::string("ab"));
  QCOMPARE(convertLinefeedsFromLf("\n\n", ""), std::string(""));
}

void StringTests::formatSubstitutesPositionalArguments()
{
  QCOMPARE(format("%{1}-%{2}", "a", "b"), std::string("a-b"));
  QCOMPARE(format("%{2}%{1}", "a", "b"), std::string("ba"));
}

void StringTests::formatKeepsLiteralPercent()
{
  QCOMPARE(format("100%%"), std::string("100%"));
  QCOMPARE(format("%{1}%%", "x"), std::string("x%"));
}

void StringTests::formatHandlesRepeatedIndexes()
{
  // 同一个位置可以被引用多次。
  QCOMPARE(format("%{1}-%{1}", "a", "b"), std::string("a-a"));
}

void StringTests::formatLeavesInvalidPlaceholdersAlone()
{
  // 下标不是正整数、或者右括号不对，都不是合法的占位符，原样留下。
  QCOMPARE(format("%{0}", "a", "b"), std::string("%{0}"));
  QCOMPARE(format("%{1", "a", "b"), std::string("%{1"));
  QCOMPARE(format("%{x}", "a", "b"), std::string("%{x}"));
}

void StringTests::formatHandlesTrailingPercent()
{
  // 结尾的百分号后面没有内容，不当作占位符。
  QCOMPARE(format("abc%"), std::string("abc%"));
}

void StringTests::sprintfFormatsLikePrintf()
{
  QCOMPARE(sprintf("%s-%d", "a", 7), std::string("a-7"));
  QCOMPARE(sprintf("%03d", 5), std::string("005"));
  QCOMPARE(sprintf("no args"), std::string("no args"));
}

void StringTests::sprintfExpandsLongResults()
{
  // 超过栈上缓冲区时改用堆分配，结果仍要完整。
  const std::string longValue(4096, 'x');
  const auto result = sprintf("%s", longValue.c_str());
  QCOMPARE(result.size(), longValue.size());
  QCOMPARE(result, longValue);
}

void StringTests::caselessLessIgnoresCase()
{
  QVERIFY(CaselessCmp::less("apple", "Banana"));
  QVERIFY(!CaselessCmp::less("Banana", "apple"));
  QVERIFY(!CaselessCmp::less("Apple", "apple"));
}

void StringTests::caselessEqualIgnoresCase()
{
  QVERIFY(CaselessCmp::equal("Apple", "aPPle"));
  QVERIFY(!CaselessCmp::equal("Apple", "apples"));
}

void StringTests::caselessCmpComparesSingleCharacters()
{
  QVERIFY(CaselessCmp::cmpLess('A', 'b'));
  QVERIFY(!CaselessCmp::cmpLess('b', 'A'));
  QVERIFY(!CaselessCmp::cmpLess('a', 'A'));
}

void StringTests::caselessOperatorMatchesLess()
{
  const CaselessCmp cmp;
  QVERIFY(cmp("apple", "Banana"));
  QVERIFY(!cmp("Banana", "apple"));
}

void StringTests::caselessComparesDifferentLengths()
{
  // 前缀相同时短的那个更小。
  QVERIFY(CaselessCmp::less("app", "apple"));
  QVERIFY(!CaselessCmp::less("apple", "app"));
}

QTEST_GUILESS_MAIN(StringTests)
#include "StringTests.moc"
