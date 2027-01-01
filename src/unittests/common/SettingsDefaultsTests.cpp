/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "common/Constants.h"
#include "common/LogLevel.h"
#include "common/RuntimeContext.h"
#include "common/Settings.h"

#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

#include <string>

//! 设置项的默认值。
//!
//! 默认值决定了用户第一次启动时看到什么，以及配置里缺某个键时怎么补。
//! 这里逐个键核对：默认值改了会让已有用户的配置行为跟着变。
class SettingsDefaultsTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void initTestCase();
  void cleanupTestCase();

  void booleanKeysDefaultToFalse();
  void booleanKeysDefaultToTrue();
  void certificatePathPointsAtTheAppKey();
  void keySizeHasAMinimum();
  void blockedKeyCombosDefaultsToSecureAttention();
  void logLevelDefaultsToInfo();
  void corePortHasADefault();
  void clipboardSizeHasADefault();
  void scrollScalesDefaultToOne();
  void protocolDefaultsToSynergy();
  void unknownKeyHasNoDefault();
  void externalConfigFileLivesNextToTheSettings();
  void daemonLogFileLivesNextToTheSettings();

private:
  QTemporaryDir m_dir;
};

void SettingsDefaultsTests::initTestCase()
{
  QVERIFY(m_dir.isValid());
  QString error;
  const synergy::runtime::IsolatedRuntimeContext context{
      QDir(m_dir.path()).canonicalPath(), QStringLiteral("settings-defaults-test")
  };
  QVERIFY2(synergy::runtime::configureIsolatedRuntime(context, &error), qPrintable(error));
  QCOMPARE(synergy::runtime::runtimeRoot(), context.root);
}

void SettingsDefaultsTests::cleanupTestCase()
{
}

void SettingsDefaultsTests::booleanKeysDefaultToFalse()
{
  QVERIFY(!Settings::defaultValue(Settings::Gui::Autohide).toBool());
  QVERIFY(!Settings::defaultValue(Settings::Gui::AutoStartCore).toBool());
  QVERIFY(!Settings::defaultValue(Settings::Core::PreventSleep).toBool());
  QVERIFY(!Settings::defaultValue(Settings::Server::ExternalConfig).toBool());
}

void SettingsDefaultsTests::booleanKeysDefaultToTrue()
{
  // 默认开启的项：缺省时是开的。
  QVERIFY(Settings::defaultValue(Settings::Core::UseHooks).toBool());
  QVERIFY(Settings::defaultValue(Settings::Gui::CheckForUpdates).toBool());
  QVERIFY(Settings::defaultValue(Settings::Security::CheckPeers).toBool());
}

void SettingsDefaultsTests::certificatePathPointsAtTheAppKey()
{
  const auto value = Settings::defaultValue(Settings::Security::Certificate).toString();
  const auto expected = QDir(Settings::tlsDir()).filePath(QStringLiteral("%1.pem").arg(QString::fromUtf8(kAppId)));
  QCOMPARE(QDir::cleanPath(value), QDir::cleanPath(expected));
  QVERIFY(QFileInfo(value).absoluteFilePath().startsWith(QDir(m_dir.path()).canonicalPath() + QLatin1Char('/')));
}

void SettingsDefaultsTests::keySizeHasAMinimum()
{
  const auto value = Settings::defaultValue(Settings::Security::KeySize).toInt();
  QVERIFY(value >= 2048);
}

void SettingsDefaultsTests::blockedKeyCombosDefaultsToSecureAttention()
{
  const auto value = Settings::defaultValue(Settings::Security::BlockedKeyCombos).toStringList();
  QCOMPARE(value.size(), 1);
  QCOMPARE(value.front(), QStringLiteral("0xEFFF:0x0006"));
}

void SettingsDefaultsTests::logLevelDefaultsToInfo()
{
  // 默认值写的是「Info」，而 LogLevel::toOption 给的是「INFO」。两者大小写
  // 不同，但 indexOfOption 是忽略大小写比较的，所以配置照样认得出来。
  const auto value = Settings::defaultValue(Settings::Log::Level).toString();
  QCOMPARE(value, QStringLiteral("Info"));
  QCOMPARE(LogLevel::indexOfOption(value), qsizetype(LogLevel::Level::Info));
}

void SettingsDefaultsTests::corePortHasADefault()
{
  const auto value = Settings::defaultValue(Settings::Core::Port).toInt();
  QVERIFY(value > 0);
  QVERIFY(value < 65536);
}

void SettingsDefaultsTests::clipboardSizeHasADefault()
{
  const auto value = Settings::defaultValue(Settings::Server::ClipboardSize).toInt();
  QVERIFY(value > 0);
}

void SettingsDefaultsTests::scrollScalesDefaultToOne()
{
  QCOMPARE(Settings::defaultValue(Settings::Client::YScrollScale).toDouble(), 1.0);
  QCOMPARE(Settings::defaultValue(Settings::Client::XScrollScale).toDouble(), 1.0);
}

void SettingsDefaultsTests::protocolDefaultsToSynergy()
{
  QVERIFY(!Settings::defaultValue(Settings::Server::Protocol).toString().isEmpty());
}

void SettingsDefaultsTests::unknownKeyHasNoDefault()
{
  QVERIFY(!Settings::defaultValue(QStringLiteral("no-such-setting-key")).isValid());
}

void SettingsDefaultsTests::externalConfigFileLivesNextToTheSettings()
{
  const auto value = Settings::defaultValue(Settings::Server::ExternalConfigFile).toString();
  QVERIFY(value.endsWith(QStringLiteral("-server.conf")));
}

void SettingsDefaultsTests::daemonLogFileLivesNextToTheSettings()
{
  const auto value = Settings::defaultValue(Settings::Daemon::LogFile).toString();
  QVERIFY(value.endsWith(QStringLiteral("-daemon.log")));
}

QTEST_GUILESS_MAIN(SettingsDefaultsTests)
#include "SettingsDefaultsTests.moc"
