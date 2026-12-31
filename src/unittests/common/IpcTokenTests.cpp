/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "common/IpcToken.h"
#include "common/RuntimeContext.h"
#include "common/Settings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using synergy::generateIpcToken;
using synergy::ipcTokenPath;
using synergy::readIpcToken;
using synergy::writeIpcToken;

namespace {

//! 令牌是服务端和界面之间的握手凭据。测试全程跑在隔离运行时里，
//! 不碰真实用户目录中正在使用的那份。
//!
//! 隔离运行时由 RuntimeContext 提供，它是项目给测试准备的唯一入口：
//! 根目录必须是临时目录下的规范路径，配置一次后在整个进程内固定。
class IpcTokenTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void initTestCase();
  void cleanupTestCase();

  void generatedTokenIsSixtyFourHexCharacters();
  void generatedTokensDiffer();
  void generatedTokenCoversFullByteRange();
  void readReturnsEmptyWhenFileIsMissing();
  void writtenTokenReadsBack();
  void writeRejectsEmptyToken();
  void writeReplacesPreviousToken();
  void readTrimsTrailingWhitespace();
  void pathSitsUnderTheSettingsDirectory();

private:
  std::unique_ptr<QTemporaryDir> m_root;
};

void IpcTokenTests::initTestCase()
{
  m_root = std::make_unique<QTemporaryDir>();
  QVERIFY2(m_root->isValid(), "could not create a disposable runtime root");

  QString error;
  const bool configured = synergy::runtime::configureIsolatedRuntime(
      {QDir(m_root->path()).canonicalPath(), QStringLiteral("ipc-token-tests")}, &error
  );
  QVERIFY2(configured, qPrintable(error));

  // 设置要落在隔离根里，后面的路径断言都以此为前提。
  QVERIFY2(
      QFileInfo(Settings::settingsPath()).absolutePath().startsWith(QDir(m_root->path()).canonicalPath()),
      qPrintable(QStringLiteral("settings path escaped the disposable root: %1").arg(Settings::settingsPath()))
  );
}

void IpcTokenTests::cleanupTestCase()
{
  m_root.reset();
}

void IpcTokenTests::generatedTokenIsSixtyFourHexCharacters()
{
  const auto token = generateIpcToken();

  // 32 字节转十六进制就是 64 个字符，握手协议按这个长度校验。
  QCOMPARE(token.size(), 64);
  for (const auto character : token) {
    const auto isHex = (character >= QLatin1Char('0') && character <= QLatin1Char('9')) ||
                       (character >= QLatin1Char('a') && character <= QLatin1Char('f'));
    QVERIFY2(isHex, qPrintable(QStringLiteral("unexpected character in token: %1").arg(character)));
  }
}

void IpcTokenTests::generatedTokensDiffer()
{
  // 连续生成两个必须不同：相同说明随机源退化了，令牌就形同虚设。
  QVERIFY(generateIpcToken() != generateIpcToken());
}

void IpcTokenTests::generatedTokenCoversFullByteRange()
{
  // 每个字节取自 0-255 的全域。取足够多样本后应该能见到高位字节（>= 0x80）；
  // 只出现低位说明随机数被截断成了 7 位，令牌空间会少一半。
  bool sawHighByte = false;
  for (int attempt = 0; attempt < 64 && !sawHighByte; ++attempt) {
    const auto token = generateIpcToken();
    for (int index = 0; index + 1 < token.size(); index += 2) {
      if (token.mid(index, 2).toInt(nullptr, 16) >= 0x80) {
        sawHighByte = true;
        break;
      }
    }
  }
  QVERIFY2(sawHighByte, "no token byte reached 0x80; the generator looks truncated to 7 bits");
}

void IpcTokenTests::readReturnsEmptyWhenFileIsMissing()
{
  QVERIFY(readIpcToken(QStringLiteral("absent-server")).isEmpty());
}

void IpcTokenTests::writtenTokenReadsBack()
{
  const auto token = generateIpcToken();
  QVERIFY(writeIpcToken(QStringLiteral("synergy-core"), token));
  QCOMPARE(readIpcToken(QStringLiteral("synergy-core")), token);
}

void IpcTokenTests::writeRejectsEmptyToken()
{
  // 空令牌会让握手变成谁都能连，必须拒绝写。
  QVERIFY(!writeIpcToken(QStringLiteral("rejects-empty"), QString()));
  QVERIFY(readIpcToken(QStringLiteral("rejects-empty")).isEmpty());
}

void IpcTokenTests::writeReplacesPreviousToken()
{
  // 重启服务会换新令牌，旧令牌不能残留在文件里。
  const auto first = generateIpcToken();
  const auto second = generateIpcToken();
  QVERIFY(writeIpcToken(QStringLiteral("rotates"), first));
  QVERIFY(writeIpcToken(QStringLiteral("rotates"), second));
  QCOMPARE(readIpcToken(QStringLiteral("rotates")), second);
}

void IpcTokenTests::readTrimsTrailingWhitespace()
{
  // 写入端可能带换行，读回来必须是干净的令牌。
  QFile file(ipcTokenPath(QStringLiteral("trimmed")));
  QVERIFY(file.open(QIODevice::WriteOnly));
  QVERIFY(file.write("deadbeef\r\n") > 0);
  file.close();

  QCOMPARE(readIpcToken(QStringLiteral("trimmed")), QStringLiteral("deadbeef"));
}

void IpcTokenTests::pathSitsUnderTheSettingsDirectory()
{
  // 令牌和服务配置同目录，安装版里两者共享同一套目录权限。
  const auto path = ipcTokenPath(QStringLiteral("synergy-daemon"));
  QCOMPARE(QFileInfo(path).absolutePath(), QDir(Settings::settingsPath()).absolutePath());
  QCOMPARE(QFileInfo(path).fileName(), QStringLiteral("synergy-daemon.ipc-token"));
}

} // namespace

// 这个测试只碰文件系统和随机数，不需要窗口环境，用无 GUI 入口：
// 它建的是 QCoreApplication，在没有桌面会话的机器上也能跑。
QTEST_GUILESS_MAIN(IpcTokenTests)
#include "IpcTokenTests.moc"
