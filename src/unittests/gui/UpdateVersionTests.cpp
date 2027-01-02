/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "update/UpdateVersion.h"

#include <QtTest>

using synergy::gui::update::compareVersions;
using synergy::gui::update::parseVersion;

namespace {

//! 版本解析与比较是更新检查的核心纯函数。
//!
//! 更新检查用它判定「远端版本比当前新才提示升级」，比较错一个边界就会
//! 漏提示或反复提示。这里把排序边界钉死：前导 v、缺省补零、build
//! metadata 不参与排序、prerelease 低于同号正式版、多位数不按字符串比。
class UpdateVersionTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void parsesPlainVersion();
  void stripsLeadingV();
  void dropsBuildMetadata();
  void padsMissingComponents();
  void rejectsGarbage();
  void invalidSortsBeforeValid();
  void releaseOutranksPrerelease();
  void prereleaseIdentifiersCompareNumerically();
  void multiDigitComponentsCompareNumerically();
  void equalVersionsCompareZero();
};

void UpdateVersionTests::parsesPlainVersion()
{
  const auto parsed = parseVersion(QString::fromUtf8("1.2.3"));
  QVERIFY(parsed.valid);
  QCOMPARE(parsed.numbers.size(), 3);
  QCOMPARE(parsed.numbers.at(0), 1);
  QCOMPARE(parsed.numbers.at(1), 2);
  QCOMPARE(parsed.numbers.at(2), 3);
  QVERIFY(parsed.prerelease.isEmpty());
}

void UpdateVersionTests::stripsLeadingV()
{
  QVERIFY(parseVersion(QString::fromUtf8("v2.1.0")).valid);
  QVERIFY(parseVersion(QString::fromUtf8("V2.1.0")).valid);
  QCOMPARE(parseVersion(QString::fromUtf8("v2.1.0")).numbers.at(0), 2);
}

void UpdateVersionTests::dropsBuildMetadata()
{
  const auto parsed = parseVersion(QString::fromUtf8("1.2.3-dev+build.7"));
  QVERIFY(parsed.valid);
  QCOMPARE(parsed.numbers.at(2), 3);
  QCOMPARE(parsed.prerelease.size(), 1);
  QCOMPARE(parsed.prerelease.at(0), QStringLiteral("dev"));
  // build metadata 永不参与排序：同号版本带不同 metadata 相等。
  QCOMPARE(compareVersions(QString::fromUtf8("1.2.3+abc"), QString::fromUtf8("1.2.3+def")), 0);
}

void UpdateVersionTests::padsMissingComponents()
{
  // 缺省分量补零后与完整三段相等，这与编译期版本号对齐的场景一致。
  const auto parsed = parseVersion(QString::fromUtf8("1"));
  QVERIFY(parsed.valid);
  QCOMPARE(parsed.numbers.size(), 3);
  QCOMPARE(parsed.numbers.at(1), 0);
  QCOMPARE(parsed.numbers.at(2), 0);
  QCOMPARE(compareVersions(QString::fromUtf8("1"), QString::fromUtf8("1.0.0")), 0);
  QCOMPARE(compareVersions(QString::fromUtf8("1.2"), QString::fromUtf8("1.2.0")), 0);
}

void UpdateVersionTests::rejectsGarbage()
{
  for (const auto *garbage : {"", "abc", "1.2.x", "1..2", "-"}) {
    QVERIFY2(!parseVersion(QString::fromUtf8(garbage)).valid, garbage);
  }
}

void UpdateVersionTests::invalidSortsBeforeValid()
{
  // 无效版本恒排在有效版本之前，保证无效输入不会被当成「最新」。
  QCOMPARE(compareVersions(QString::fromUtf8("abc"), QString::fromUtf8("1.0.0")), -1);
  QCOMPARE(compareVersions(QString::fromUtf8("1.0.0"), QString::fromUtf8("abc")), 1);
  QCOMPARE(compareVersions(QString::fromUtf8(""), QString::fromUtf8("")), 0);
}

void UpdateVersionTests::releaseOutranksPrerelease()
{
  QCOMPARE(compareVersions(QString::fromUtf8("1.2.3"), QString::fromUtf8("1.2.3-rc.1")), 1);
  QCOMPARE(compareVersions(QString::fromUtf8("1.2.3-rc.1"), QString::fromUtf8("1.2.3")), -1);
  QCOMPARE(compareVersions(QString::fromUtf8("1.2.3"), QString::fromUtf8("1.2.3")), 0);
}

void UpdateVersionTests::prereleaseIdentifiersCompareNumerically()
{
  // rc.2 > rc（更长的等前缀 prerelease 更新），rc.10 > rc.9（数字比较），
  // 数字标识符排在字母标识符之前（spec 约定）。
  QCOMPARE(compareVersions(QString::fromUtf8("1.0.0-rc.2"), QString::fromUtf8("1.0.0-rc")), 1);
  QCOMPARE(compareVersions(QString::fromUtf8("1.0.0-rc.10"), QString::fromUtf8("1.0.0-rc.9")), 1);
  QCOMPARE(compareVersions(QString::fromUtf8("1.0.0-1"), QString::fromUtf8("1.0.0-alpha")), -1);
  // 超长数字标识符不能溢出：按位数比较。
  QCOMPARE(
      compareVersions(QString::fromUtf8("1.0.0-99999999999999999999"), QString::fromUtf8("1.0.0-99999999999999999998")),
      1
  );
}

void UpdateVersionTests::multiDigitComponentsCompareNumerically()
{
  // 字符串比较会认为 "1.10.0" < "1.9.0"，数字比较必须相反。
  QCOMPARE(compareVersions(QString::fromUtf8("1.10.0"), QString::fromUtf8("1.9.0")), 1);
  QCOMPARE(compareVersions(QString::fromUtf8("2.0.0"), QString::fromUtf8("1.99.99")), 1);
  QCOMPARE(compareVersions(QString::fromUtf8("1.2.3"), QString::fromUtf8("1.2.4")), -1);
}

void UpdateVersionTests::equalVersionsCompareZero()
{
  QCOMPARE(compareVersions(QString::fromUtf8("2.1.26"), QString::fromUtf8("2.1.26")), 0);
  QCOMPARE(compareVersions(QString::fromUtf8("1"), QString::fromUtf8("1")), 0);
  QCOMPARE(compareVersions(QString::fromUtf8("1.2.3-rc.1"), QString::fromUtf8("1.2.3-rc.1")), 0);
}

} // namespace

QTEST_GUILESS_MAIN(UpdateVersionTests)
#include "UpdateVersionTests.moc"
