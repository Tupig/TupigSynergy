/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "arch/win32/ArchMiscWindows.h"

#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>
#include <QTest>

#include <windows.h>

//! 注册表读写的行为。
//!
//! 应用把窗口位置、启动项等存在注册表里，读写错了用户就找不到自己的设置。
//! 用例只操作构建目录中独立的应用 hive，不访问用户注册表。
class ArchMiscWindowsTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void initTestCase();
  void cleanupTestCase();

  void addKeyCreatesTheKey();
  void openKeyFailsForMissingKey();
  void openKeyWithPathWalksEveryLevel();
  void deleteKeyRemovesTheKey();
  void typeOfValueReportsTheStoredType();
  void typeOfValueReportsMissingValue();
  void stringValueRoundTrips();
  void emptyStringReplacesExistingValue();
  void stringValueWithWideCharactersRoundTrips();
  void intValueRoundTrips();
  void readValueIntReturnsZeroForMissingValue();
  void readValueStringReturnsEmptyForMissingValue();
  void malformedStringIsRejected();
  void closeKeyAcceptsNull();

private:
  //! 每次返回独立句柄：被测函数会关闭传入的父句柄。
  HKEY openTestRoot();
  QTemporaryDir m_dir{QCoreApplication::applicationDirPath() + QStringLiteral("/registry-fixture-XXXXXX")};
  HKEY m_hive = nullptr;
};

HKEY ArchMiscWindowsTests::openTestRoot()
{
  HKEY result = nullptr;
  if (!m_hive || RegOpenKeyExW(m_hive, L"", 0, KEY_ALL_ACCESS, &result) != ERROR_SUCCESS)
    return nullptr;
  return result;
}

void ArchMiscWindowsTests::initTestCase()
{
  QVERIFY(m_dir.isValid());
  const auto file = QDir(m_dir.path()).filePath(QStringLiteral("test.hiv")).toStdWString();
  const auto status = RegLoadAppKeyW(file.c_str(), &m_hive, KEY_ALL_ACCESS, REG_PROCESS_APPKEY, 0);
  QVERIFY2(status == ERROR_SUCCESS, qPrintable(QStringLiteral("RegLoadAppKeyW 失败：%1").arg(status)));
}

void ArchMiscWindowsTests::cleanupTestCase()
{
  if (m_hive) {
    const auto status = RegCloseKey(m_hive);
    m_hive = nullptr;
    QCOMPARE(status, LSTATUS(ERROR_SUCCESS));
  }
}

void ArchMiscWindowsTests::addKeyCreatesTheKey()
{
  auto root = openTestRoot();
  QVERIFY(root != nullptr);

  const auto key = ArchMiscWindows::addKey(root, TEXT("child"));
  QVERIFY(key != nullptr);
  ArchMiscWindows::closeKey(key);

  // 键确实建出来了：再打开一次能找到。
  auto again = openTestRoot();
  QVERIFY(again != nullptr);
  const auto found = ArchMiscWindows::openKey(again, TEXT("child"));
  QVERIFY(found != nullptr);
  ArchMiscWindows::closeKey(found);
}

void ArchMiscWindowsTests::openKeyFailsForMissingKey()
{
  auto root = openTestRoot();
  QVERIFY(root != nullptr);

  // 不存在的键：openKey 返回空，并且把传入的 key 关掉了。
  const auto key = ArchMiscWindows::openKey(root, TEXT("no-such-key"));
  QVERIFY(key == nullptr);
}

void ArchMiscWindowsTests::openKeyWithPathWalksEveryLevel()
{
  auto root = openTestRoot();
  QVERIFY(root != nullptr);

  const TCHAR *const path[] = {TEXT("level1"), TEXT("level2"), TEXT("level3"), nullptr};
  const auto key = ArchMiscWindows::addKey(root, path);
  QVERIFY(key != nullptr);
  ArchMiscWindows::closeKey(key);

  // 每一级都建出来了。
  auto again = openTestRoot();
  QVERIFY(again != nullptr);
  const auto found = ArchMiscWindows::openKey(again, path);
  QVERIFY(found != nullptr);
  ArchMiscWindows::closeKey(found);
}

void ArchMiscWindowsTests::deleteKeyRemovesTheKey()
{
  auto root = openTestRoot();
  QVERIFY(root != nullptr);

  const auto key = ArchMiscWindows::addKey(root, TEXT("doomed"));
  QVERIFY(key != nullptr);
  ArchMiscWindows::closeKey(key);

  auto again = openTestRoot();
  QVERIFY(again != nullptr);
  ArchMiscWindows::deleteKey(again, TEXT("doomed"));
  ArchMiscWindows::closeKey(again);

  // 删掉了就再也打不开。
  auto third = openTestRoot();
  QVERIFY(third != nullptr);
  const auto missing = ArchMiscWindows::openKey(third, TEXT("doomed"));
  QVERIFY(missing == nullptr);
}

void ArchMiscWindowsTests::typeOfValueReportsTheStoredType()
{
  auto root = openTestRoot();
  QVERIFY(root != nullptr);
  const auto key = ArchMiscWindows::addKey(root, TEXT("typed"));
  QVERIFY(key != nullptr);

  ArchMiscWindows::setValue(key, TEXT("text"), std::string("hello"));
  QCOMPARE(ArchMiscWindows::typeOfValue(key, TEXT("text")), ArchMiscWindows::kSTRING);

  ArchMiscWindows::setValue(key, TEXT("number"), DWORD(42));
  QCOMPARE(ArchMiscWindows::typeOfValue(key, TEXT("number")), ArchMiscWindows::kUINT);

  ArchMiscWindows::closeKey(key);
}

void ArchMiscWindowsTests::typeOfValueReportsMissingValue()
{
  auto root = openTestRoot();
  QVERIFY(root != nullptr);
  const auto key = ArchMiscWindows::addKey(root, TEXT("typed"));
  QVERIFY(key != nullptr);

  QCOMPARE(ArchMiscWindows::typeOfValue(key, TEXT("absent")), ArchMiscWindows::kNO_VALUE);
  ArchMiscWindows::closeKey(key);
}

void ArchMiscWindowsTests::stringValueRoundTrips()
{
  auto root = openTestRoot();
  QVERIFY(root != nullptr);
  const auto key = ArchMiscWindows::addKey(root, TEXT("strings"));
  QVERIFY(key != nullptr);

  // setValue 写的是原始字节，读的时候按宽字符读，所以内容得是 ASCII。
  ArchMiscWindows::setValue(key, TEXT("name"), std::string("value"));
  QCOMPARE(ArchMiscWindows::readValueString(key, TEXT("name")), std::wstring(L"value"));

  ArchMiscWindows::closeKey(key);
}

void ArchMiscWindowsTests::emptyStringReplacesExistingValue()
{
  auto root = openTestRoot();
  QVERIFY(root != nullptr);
  const auto key = ArchMiscWindows::addKey(root, TEXT("empty-string"));
  QVERIFY(key != nullptr);
  ArchMiscWindows::setValue(key, TEXT("value"), std::string("previous"));
  ArchMiscWindows::setValue(key, TEXT("value"), std::string());
  QCOMPARE(ArchMiscWindows::typeOfValue(key, TEXT("value")), ArchMiscWindows::kSTRING);
  QVERIFY(ArchMiscWindows::readValueString(key, TEXT("value")).empty());
  ArchMiscWindows::closeKey(key);
}

void ArchMiscWindowsTests::stringValueWithWideCharactersRoundTrips()
{
  auto root = openTestRoot();
  QVERIFY(root != nullptr);
  const auto key = ArchMiscWindows::addKey(root, TEXT("strings"));
  QVERIFY(key != nullptr);

  // 窄字符串按 UTF-8 转成宽字符写入，读回来应该一致。
  ArchMiscWindows::setValue(key, TEXT("wide"), std::string("\xE4\xBD\xA0\xE5\xA5\xBD"));
  QCOMPARE(ArchMiscWindows::readValueString(key, TEXT("wide")), std::wstring(L"\x4F60\x597D"));

  ArchMiscWindows::closeKey(key);
}

void ArchMiscWindowsTests::intValueRoundTrips()
{
  auto root = openTestRoot();
  QVERIFY(root != nullptr);
  const auto key = ArchMiscWindows::addKey(root, TEXT("numbers"));
  QVERIFY(key != nullptr);

  ArchMiscWindows::setValue(key, TEXT("count"), DWORD(1234));
  QCOMPARE(ArchMiscWindows::readValueInt(key, TEXT("count")), DWORD(1234));

  ArchMiscWindows::closeKey(key);
}

void ArchMiscWindowsTests::readValueIntReturnsZeroForMissingValue()
{
  auto root = openTestRoot();
  QVERIFY(root != nullptr);
  const auto key = ArchMiscWindows::addKey(root, TEXT("numbers"));
  QVERIFY(key != nullptr);

  QCOMPARE(ArchMiscWindows::readValueInt(key, TEXT("absent")), DWORD(0));
  ArchMiscWindows::closeKey(key);
}

void ArchMiscWindowsTests::readValueStringReturnsEmptyForMissingValue()
{
  auto root = openTestRoot();
  QVERIFY(root != nullptr);
  const auto key = ArchMiscWindows::addKey(root, TEXT("strings"));
  QVERIFY(key != nullptr);

  QVERIFY(ArchMiscWindows::readValueString(key, TEXT("absent")).empty());
  ArchMiscWindows::closeKey(key);
}

void ArchMiscWindowsTests::malformedStringIsRejected()
{
  auto root = openTestRoot();
  QVERIFY(root != nullptr);
  const auto key = ArchMiscWindows::addKey(root, TEXT("malformed-string"));
  QVERIFY(key != nullptr);
  const BYTE data[] = {0x41};
  QCOMPARE(RegSetValueExW(key, L"value", 0, REG_SZ, data, sizeof(data)), LSTATUS(ERROR_SUCCESS));
  QVERIFY(ArchMiscWindows::readValueString(key, TEXT("value")).empty());
  ArchMiscWindows::closeKey(key);
}

void ArchMiscWindowsTests::closeKeyAcceptsNull()
{
  // 传空键不该崩。
  ArchMiscWindows::closeKey(nullptr);
}

QTEST_GUILESS_MAIN(ArchMiscWindowsTests)
#include "ArchMiscWindowsTests.moc"
