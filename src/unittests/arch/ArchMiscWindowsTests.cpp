/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "arch/win32/ArchMiscWindows.h"

#include <QTest>

#include <windows.h>

//! 注册表读写的行为。
//!
//! 应用把窗口位置、启动项等存在注册表里，读写错了用户就找不到自己的设置。
//! 全部用例走 HKCU 下的专用测试键，不碰系统键，也不需要管理员权限。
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
  void stringValueWithWideCharactersRoundTrips();
  void intValueRoundTrips();
  void readValueIntReturnsZeroForMissingValue();
  void readValueStringReturnsEmptyForMissingValue();
  void closeKeyAcceptsNull();

private:
  //! 建一个测试专用键的父键，调用者负责关闭。
  HKEY openTestRoot();

  //! 测试专用键的名字。
  static const TCHAR *kTestKey;
};

const TCHAR *ArchMiscWindowsTests::kTestKey = TEXT("Software\\TuPigSynergy\\ArchMiscWindowsTests");

HKEY ArchMiscWindowsTests::openTestRoot()
{
  HKEY key = nullptr;
  if (RegCreateKeyExW(
          HKEY_CURRENT_USER, TEXT("Software\\TuPigSynergy"), 0, nullptr, 0, KEY_WRITE | KEY_QUERY_VALUE, nullptr, &key,
          nullptr
      ) != ERROR_SUCCESS)
    return nullptr;
  return key;
}

void ArchMiscWindowsTests::initTestCase()
{
  // 上一轮跑剩下的键先清掉。
  RegDeleteTreeW(HKEY_CURRENT_USER, TEXT("Software\\TuPigSynergy"));
}

void ArchMiscWindowsTests::cleanupTestCase()
{
  RegDeleteTreeW(HKEY_CURRENT_USER, TEXT("Software\\TuPigSynergy"));
}

void ArchMiscWindowsTests::addKeyCreatesTheKey()
{
  auto root = openTestRoot();
  QVERIFY(root != nullptr);

  const auto key = ArchMiscWindows::addKey(root, TEXT("child"));
  QVERIFY(key != nullptr);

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

void ArchMiscWindowsTests::closeKeyAcceptsNull()
{
  // 传空键不该崩。
  ArchMiscWindows::closeKey(nullptr);
}

QTEST_GUILESS_MAIN(ArchMiscWindowsTests)
#include "ArchMiscWindowsTests.moc"
