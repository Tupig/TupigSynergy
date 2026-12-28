/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Deskflow Developers
 * SPDX-FileCopyrightText: (C) 2021 Barrier Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "FingerprintDatabase.h"

#include "SecureUtils.h"
#include "base/Log.h"
#include "common/IpcToken.h"
#include "ipc/CoreIpc.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QTextStream>

void FingerprintDatabase::read(const QString &path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return;
  QTextStream in(&file);
  readStream(in);
}

void FingerprintDatabase::readStream(QTextStream &in)
{
  // 确保流里有东西可读
  if (!in.device() && !in.string())
    return;

  if (in.device() && !in.device()->isReadable())
    return;

  if (in.string() && in.string()->isEmpty())
    return;

  QString line;
  while (!in.atEnd()) {
    line = in.readLine();
    if (line.isEmpty())
      continue;
    auto fingerprint = Fingerprint::fromDbLine(line);
    if (!fingerprint.isValid()) {
      continue;
    }
    m_fingerprints.append(fingerprint);
  }
}

bool FingerprintDatabase::write(const QString &path)
{
  const auto dir = QFileInfo(path).absolutePath();
  if (!QDir().mkpath(dir)) {
    return false;
  }
  // 尽力收紧信任库所在的系统目录权限，避免其他本地用户替换或篡改信任库；
  // 没有 DACL（自主访问控制列表）的平台不做处理。
  if (!synergy::restrictSystemDirectoryPermissions(dir)) {
    LOG_WARN("failed to restrict the trust store directory: %s", qPrintable(dir));
  }

  // 原子写入：写入要么全部完成，要么不生效，避免磁盘满或权限不足时留下不完整的信任库
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly))
    return false;
  QTextStream out(&file);
  if (!writeStream(out)) {
    file.cancelWriting();
    return false;
  }
  out.flush();
  if (out.status() != QTextStream::Ok) {
    file.cancelWriting();
    return false;
  }
  if (!file.commit()) {
    return false;
  }

  // 信任库决定接受哪些对端，不能让其他本地用户接触到。
  if (!synergy::restrictSecretFilePermissions(path)) {
    LOG_WARN("failed to restrict the trust store file: %s", qPrintable(path));
    return false;
  }
  return true;
}

bool FingerprintDatabase::writeStream(QTextStream &out)
{
  // 确保流有地方可写
  if (!out.device() && !out.string())
    return false;

  if (out.device() && !out.device()->isWritable())
    return false;

  for (const auto &fingerprint : std::as_const(m_fingerprints)) {
    out << fingerprint.toDbLine() << "\n";
  }
  return out.status() == QTextStream::Ok;
}

void FingerprintDatabase::clear()
{
  m_fingerprints.clear();
}

void FingerprintDatabase::addTrusted(const Fingerprint &fingerprint)
{
  if (isTrusted(fingerprint)) {
    return;
  }
  m_fingerprints.append(fingerprint);
}

bool FingerprintDatabase::isTrusted(const Fingerprint &fingerprint) const
{
  return m_fingerprints.contains(fingerprint);
}

bool fingerprintIsTrusted(const Fingerprint &fingerprint, const QString &databasePath)
{
  if (!fingerprint.isValid())
    return false;

  const auto formatted = synergy::formatSSLFingerprint(fingerprint.data, false);
  LOG_DEBUG("peer fingerprint: %s", qPrintable(formatted));
  ipcSendToClient(QStringLiteral("peerFingerprint"), formatted);

  FingerprintDatabase db;
  db.read(databasePath);
  if (QFile::exists(databasePath) && db.fingerprints().empty()) {
    LOG_ERR("failed to open trusted fingerprints file: %s", qPrintable(databasePath));
    return false;
  }
  if (!db.fingerprints().empty()) {
    LOG_DEBUG("read %d fingerprint(s) from file: %s", db.fingerprints().size(), qPrintable(databasePath));
  }
  if (!db.isTrusted(fingerprint)) {
    LOG_WARN(QT_TRANSLATE_NOOP("EngineLogMessages", "fingerprint does not match trusted fingerprint"));
    return false;
  }

  LOG_DEBUG("fingerprint matches trusted fingerprint");
  return true;
}
