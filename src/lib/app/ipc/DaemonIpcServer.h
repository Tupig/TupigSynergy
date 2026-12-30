/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025-2026 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "IpcServer.h"

#include <QObject>
#include <QString>

class QLocalSocket;

namespace synergy::core::ipc {

class DaemonIpcServer : public IpcServer
{
  Q_OBJECT

public:
  explicit DaemonIpcServer(QObject *parent, const QString &logFilename);

  /**
   * @brief 把启动失败回推给所有已连接的界面。
   *
   * watchdog 在自己的线程上发现启动失败，而套接字属于本对象所在的
   * 主线程。调用方应以排队方式投递到这里，别在线程外直接写套接字。
   *
   * @param launchId 发起这次启动的标识；界面据此忽略过期报告。
   * @param reason 失败原因；空字符串按未知错误处理。
   */
  void reportStartFailure(const QString &launchId, const QString &reason);

Q_SIGNALS:
  void startRequested(const QString &launchId);
  void stopRequested(const QString &launchId);

private:
  void processCommand(QLocalSocket *clientSocket, const QString &command, const QStringList &parts) override;
  void processLogLevel(QLocalSocket *&clientSocket, const QStringList &messageParts);
  void processConfigFile(QLocalSocket *&clientSocket, const QStringList &messageParts);

private:
  const QString m_logFilename;
};

} // namespace synergy::core::ipc
