/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "common/QSettingsProxy.h"
#include "common/RuntimeContext.h"

#include <QDir>
#include <QTemporaryDir>
#include <QTest>

//! QSettingsProxy 的行为。
//!
//! 它是设置读写的唯一入口，设置迁移、旧版兼容和本次会话的覆盖都靠它。
//! 行为变了，用户升级后会看到设置丢失或读错位置，所以这里逐项钉住。
class QSettingsProxyTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void initTestCase();
  void cleanupTestCase();

  void loadReadsBackWrittenValues();
  void loadWithEmptyNameUsesLegacySettings();
  void valueWithoutDefaultIsInvalid();
  void valueWithDefaultFallsBack();
  void containsReflectsWrittenKeys();
  void removeDropsTheKey();
  void groupsScopeKeys();
  void arraysRoundTripValues();
  void clearRemovesEverything();
  void syncPersistsToDisk();
  void fileNamePointsAtTheLoadedFile();

private:
  QString m_settingsFile;
  QTemporaryDir m_dir;
};

void QSettingsProxyTests::initTestCase()
{
  QVERIFY(m_dir.isValid());
  QString error;
  const synergy::runtime::IsolatedRuntimeContext context{
      QDir(m_dir.path()).canonicalPath(), QStringLiteral("qsettings-proxy-test")
  };
  QVERIFY2(synergy::runtime::configureIsolatedRuntime(context, &error), qPrintable(error));
  m_settingsFile = QDir(m_dir.path()).filePath(QStringLiteral("proxy.ini"));
}

void QSettingsProxyTests::cleanupTestCase()
{
}

void QSettingsProxyTests::loadReadsBackWrittenValues()
{
  QSettingsProxy proxy;
  proxy.load(m_settingsFile);
  proxy.setValue(QStringLiteral("key"), QStringLiteral("value"));

  QSettingsProxy reader;
  reader.load(m_settingsFile);
  QCOMPARE(reader.value(QStringLiteral("key")).toString(), QStringLiteral("value"));
}

void QSettingsProxyTests::loadWithEmptyNameUsesLegacySettings()
{
  // 传空文件名要走旧版设置，不能崩。
  QSettingsProxy proxy;
  proxy.load(QString());
  const auto expected = QDir(QDir(m_dir.path()).canonicalPath()).filePath(QStringLiteral("legacy/user.ini"));
  QCOMPARE(QDir::cleanPath(proxy.fileName()), QDir::cleanPath(expected));
  proxy.setValue(QStringLiteral("legacy-key"), QStringLiteral("legacy-value"));
  QCOMPARE(proxy.value(QStringLiteral("legacy-key")).toString(), QStringLiteral("legacy-value"));
}

void QSettingsProxyTests::valueWithoutDefaultIsInvalid()
{
  QSettingsProxy proxy;
  proxy.load(m_settingsFile);
  QVERIFY(!proxy.value(QStringLiteral("missing")).isValid());
}

void QSettingsProxyTests::valueWithDefaultFallsBack()
{
  QSettingsProxy proxy;
  proxy.load(m_settingsFile);
  QCOMPARE(proxy.value(QStringLiteral("missing"), QStringLiteral("fallback")).toString(), QStringLiteral("fallback"));
}

void QSettingsProxyTests::containsReflectsWrittenKeys()
{
  QSettingsProxy proxy;
  proxy.load(m_settingsFile);
  proxy.setValue(QStringLiteral("present"), 1);
  QVERIFY(proxy.contains(QStringLiteral("present")));
  QVERIFY(!proxy.contains(QStringLiteral("absent")));
}

void QSettingsProxyTests::removeDropsTheKey()
{
  QSettingsProxy proxy;
  proxy.load(m_settingsFile);
  proxy.setValue(QStringLiteral("doomed"), 1);
  proxy.remove(QStringLiteral("doomed"));
  QVERIFY(!proxy.contains(QStringLiteral("doomed")));
}

void QSettingsProxyTests::groupsScopeKeys()
{
  QSettingsProxy proxy;
  proxy.load(m_settingsFile);
  proxy.beginGroup(QStringLiteral("outer"));
  proxy.beginGroup(QStringLiteral("inner"));
  proxy.setValue(QStringLiteral("leaf"), 7);
  proxy.endGroup();
  proxy.endGroup();

  // 组内的键写成了带前缀的完整键。
  QVERIFY(proxy.contains(QStringLiteral("outer/inner/leaf")));
  QCOMPARE(proxy.value(QStringLiteral("outer/inner/leaf")).toInt(), 7);
}

void QSettingsProxyTests::arraysRoundTripValues()
{
  QSettingsProxy proxy;
  proxy.load(m_settingsFile);
  proxy.beginWriteArray(QStringLiteral("items"));
  for (int i = 0; i < 3; ++i) {
    proxy.setArrayIndex(i);
    proxy.setValue(QStringLiteral("name"), QStringLiteral("item-%1").arg(i));
  }
  proxy.endArray();

  const auto count = proxy.beginReadArray(QStringLiteral("items"));
  QCOMPARE(count, 3);
  for (int i = 0; i < count; ++i) {
    proxy.setArrayIndex(i);
    QCOMPARE(proxy.value(QStringLiteral("name")).toString(), QStringLiteral("item-%1").arg(i));
  }
  proxy.endArray();
}

void QSettingsProxyTests::clearRemovesEverything()
{
  QSettingsProxy proxy;
  proxy.load(m_settingsFile);
  proxy.setValue(QStringLiteral("a"), 1);
  proxy.setValue(QStringLiteral("b"), 2);
  proxy.clear();
  QVERIFY(!proxy.contains(QStringLiteral("a")));
  QVERIFY(!proxy.contains(QStringLiteral("b")));
}

void QSettingsProxyTests::syncPersistsToDisk()
{
  const auto path = QDir(m_dir.path()).filePath(QStringLiteral("synced.ini"));
  {
    QSettingsProxy proxy;
    proxy.load(path);
    proxy.setValue(QStringLiteral("persisted"), QStringLiteral("yes"));
    proxy.sync();
  }

  // 新开一个代理读同一个文件，内容必须在。
  QSettingsProxy reader;
  reader.load(path);
  QCOMPARE(reader.value(QStringLiteral("persisted")).toString(), QStringLiteral("yes"));
}

void QSettingsProxyTests::fileNamePointsAtTheLoadedFile()
{
  QSettingsProxy proxy;
  proxy.load(m_settingsFile);
  QCOMPARE(QFileInfo(proxy.fileName()).absoluteFilePath(), QFileInfo(m_settingsFile).absoluteFilePath());
}

QTEST_GUILESS_MAIN(QSettingsProxyTests)
#include "QSettingsProxyTests.moc"
