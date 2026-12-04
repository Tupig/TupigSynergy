/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025-2026 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "CoreIpcClient.h"

#include "common/Constants.h"

#include <QDebug>
#include <QLocalSocket>
#include <QObject>
#include <QString>

namespace synergy::gui::ipc {

CoreIpcClient::CoreIpcClient(QObject *parent, const QString &launchId)
    : IpcClient(
          parent, kCoreIpcName, QStringLiteral("core"),
#ifdef Q_OS_WIN
          QString::fromLatin1(kWindowsAppBinName),
#else
          QString::fromLatin1(kCoreBinName),
#endif
          launchId
      )
{
  // do nothing
}

void CoreIpcClient::sendStop()
{
  sendMessage(QStringLiteral("stop"));
}

void CoreIpcClient::processCommand(const QString &command, const QStringList &parts)
{
  const auto args = parts.size() >= 2 ? parts.at(1) : QString();
  Q_EMIT commandReceived(command, args);
}

} // namespace synergy::gui::ipc
