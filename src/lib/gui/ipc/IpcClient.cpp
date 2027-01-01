/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025-2026 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "IpcClient.h"

#include "common/Constants.h"
#include "common/IpcToken.h"
#include "common/RuntimeContext.h"
#include "common/VersionInfo.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QLocalSocket>
#include <QTimer>

#if defined(Q_OS_WIN)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include <aclapi.h>

#include <vector>
#else
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace synergy::gui::ipc {

namespace {

//! Split on the first '=' only. Values are paths and fingerprints, which may
//! themselves contain '='. Splitting every '=' truncates them.
QStringList splitIpcMessage(const QString &message)
{
  const auto separator = message.indexOf(QLatin1Char('='));
  if (separator < 0) {
    return {message};
  }
  return {message.left(separator), message.mid(separator + 1)};
}

#if defined(Q_OS_WIN)
//! Read the user SID out of a process token into \p buffer.
bool readTokenUserSid(HANDLE token, std::vector<unsigned char> &buffer)
{
  DWORD needed = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
  if (needed < sizeof(TOKEN_USER))
    return false;
  buffer.resize(needed);
  return GetTokenInformation(token, TokenUser, buffer.data(), static_cast<DWORD>(buffer.size()), &needed) != 0;
}

bool isRegisteredDaemonPeer(const QLocalSocket *socket)
{
  const auto pipe = reinterpret_cast<HANDLE>(static_cast<qintptr>(socket->socketDescriptor()));
  ULONG pid = 0;
  if (pipe == nullptr || pipe == INVALID_HANDLE_VALUE || !GetNamedPipeServerProcessId(pipe, &pid) || pid == 0)
    return false;

  const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (manager == nullptr)
    return false;
  const auto serviceName = QString::fromUtf8(kAppName).toStdWString();
  const SC_HANDLE service = OpenServiceW(manager, serviceName.c_str(), SERVICE_QUERY_STATUS);
  CloseServiceHandle(manager);
  if (service == nullptr)
    return false;

  SERVICE_STATUS_PROCESS status{};
  DWORD needed = 0;
  const bool found =
      QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&status), sizeof(status), &needed);
  CloseServiceHandle(service);
  return found && status.dwCurrentState == SERVICE_RUNNING && status.dwProcessId == pid;
}

//! True when the connected pipe server runs as this process's user, as
//! LocalSystem, or from the installed executable next to this GUI.
bool verifyServerIsTrusted(const QLocalSocket *socket, const QString &serverExecutable)
{
  const auto handle = reinterpret_cast<HANDLE>(static_cast<qintptr>(socket->socketDescriptor()));
  if (handle == nullptr || handle == INVALID_HANDLE_VALUE)
    return false;

  // The named-pipe object is created by the server, so its owner SID is the
  // server's user. Reading it from our own handle needs no access to the
  // server process, which a normal-user GUI is denied for a SYSTEM service.
  PSID ownerSid = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  const auto securityResult = GetSecurityInfo(
      handle, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &ownerSid, nullptr, nullptr, nullptr, &descriptor
  );

  bool trusted = false;
  if (securityResult == ERROR_SUCCESS && ownerSid != nullptr) {
    HANDLE ownToken = nullptr;
    std::vector<unsigned char> ownUser;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &ownToken)) {
      const bool ownSidRead = readTokenUserSid(ownToken, ownUser);
      CloseHandle(ownToken);
      if (ownSidRead) {
        PSID ownSid = reinterpret_cast<TOKEN_USER *>(ownUser.data())->User.Sid;
        if (EqualSid(ownerSid, ownSid))
          trusted = true;
      }
    }

    if (!trusted) {
      unsigned char systemSid[SECURITY_MAX_SID_SIZE];
      DWORD systemSidSize = sizeof(systemSid);
      if (CreateWellKnownSid(WinLocalSystemSid, nullptr, systemSid, &systemSidSize) != 0 &&
          EqualSid(ownerSid, systemSid) != 0)
        trusted = true;
    }
  }
  if (descriptor != nullptr)
    LocalFree(descriptor);
  if (trusted)
    return true;

  // Fall back to the exact installed image path when the pipe owner cannot be
  // read (older systems or a restricted pipe DACL). A low-privilege squatter
  // cannot place a binary in the install directory, which requires elevation.
  ULONG serverPid = 0;
  if (!GetNamedPipeServerProcessId(handle, &serverPid) || serverPid == 0)
    return false;

  HANDLE serverProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, serverPid);
  if (serverProcess == nullptr)
    return false;

  wchar_t imagePath[32768];
  DWORD imagePathSize = static_cast<DWORD>(sizeof(imagePath) / sizeof(imagePath[0]));
  const bool imageRead = QueryFullProcessImageNameW(serverProcess, 0, imagePath, &imagePathSize) != 0;
  CloseHandle(serverProcess);
  if (!imageRead)
    return false;

  const auto actual = QDir::cleanPath(QString::fromWCharArray(imagePath, static_cast<int>(imagePathSize)));
  const auto expected = QDir::cleanPath(QDir(QCoreApplication::applicationDirPath()).filePath(serverExecutable));
  return actual.compare(expected, Qt::CaseInsensitive) == 0;
}
#elif defined(Q_OS_LINUX)
//! True when the local socket's server runs as this process's user or as root.
bool verifyServerIsTrusted(const QLocalSocket *socket, const QString &serverExecutable)
{
  Q_UNUSED(serverExecutable)
  const int fd = static_cast<int>(socket->socketDescriptor());
  if (fd < 0)
    return false;

  struct ucred credentials = {};
  socklen_t length = sizeof(credentials);
  if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &length) != 0)
    return false;

  const auto uid = getuid();
  return credentials.uid == uid || credentials.uid == 0;
}
#else
//! macOS and other platforms: verify the peer with getpeereid().
bool verifyServerIsTrusted(const QLocalSocket *socket, const QString &serverExecutable)
{
  Q_UNUSED(serverExecutable)
  const int fd = static_cast<int>(socket->socketDescriptor());
  if (fd < 0)
    return false;

  uid_t peerUid = 0;
  gid_t peerGid = 0;
  if (getpeereid(fd, &peerUid, &peerGid) != 0)
    return false;

  return peerUid == getuid() || peerUid == 0;
}
#endif

//! Maximum connection attempts per connectToServer() call.
constexpr int kRetryLimit = 3;

//! Base delay between connection attempts; attempt N waits N * this value.
constexpr int kRetryBackoffMs = 200;
constexpr int kHandshakeTimeoutMs = 2000;

} // namespace

// QLocalSocket::errorOccurred was added in Qt 5.15; the pre-5.15 signal is
// error(QLocalSocket::LocalSocketError), which is overloaded against the
// error() const getter — qOverload disambiguates. Resolve once so the connect
// sites stay readable. With QT_NO_KEYWORDS both spellings are plain pointers.
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
static const auto kLocalSocketError = &QLocalSocket::errorOccurred;
#else
static const auto kLocalSocketError = qOverload<QLocalSocket::LocalSocketError>(&QLocalSocket::error);
#endif

IpcClient::IpcClient(
    QObject *parent, const QString &socketName, const QString &typeName, const QString &serverExecutable,
    const QString &launchId
)
    : QObject(parent),
      m_socket{new QLocalSocket(this)},
      m_socketName(
          synergy::runtime::isIsolatedRuntime() ? synergy::runtime::runtimeInstanceKey(socketName) + '-' + typeName
                                                : socketName
      ),
      m_typeName(typeName),
      m_serverExecutable(serverExecutable),
      m_launchId(launchId)
{
  m_retryTimer.setSingleShot(true);
  connect(&m_retryTimer, &QTimer::timeout, this, &IpcClient::attemptConnection);
  m_handshakeTimer.setSingleShot(true);
  connect(&m_handshakeTimer, &QTimer::timeout, this, [this] {
    disconnectFromServer();
    scheduleRetry();
  });
  connect(m_socket, &QLocalSocket::connected, this, &IpcClient::handleConnected);
  connect(m_socket, &QLocalSocket::disconnected, this, &IpcClient::handleDisconnected);
  connect(m_socket, kLocalSocketError, this, &IpcClient::handleErrorOccurred);
  connect(m_socket, &QLocalSocket::readyRead, this, &IpcClient::handleReadyRead);
}

void IpcClient::connectToServer()
{
  if (m_state == State::Connecting) {
    qWarning().noquote(
    ) << QCoreApplication::translate("GuiLogMessages", "%1 ipc client already connecting to server").arg(m_typeName);
    return;
  }

  if (m_state != State::Unconnected) {
    qDebug().noquote(
    ) << QCoreApplication::translate("EngineLogMessages", "%1 ipc client not in unconnected state, disconnecting")
             .arg(m_typeName);
    disconnectFromServer();
  }

  if (m_socket->state() != QLocalSocket::UnconnectedState) {
    qWarning().noquote(
    ) << QCoreApplication::translate("GuiLogMessages", "%1 ipc client socket not in unconnected state, disconnecting")
             .arg(m_typeName);
    disconnectFromServer();
  }

  m_retryTimer.stop();
  m_retryCount = 0;
  attemptConnection();
}

void IpcClient::attemptConnection()
{
  if (m_retryCount >= kRetryLimit) {
    qWarning().noquote(
    ) << QCoreApplication::translate("GuiLogMessages", "%1 ipc client failed to connect after %2 attempts")
             .arg(m_typeName, QString::number(kRetryLimit));
    m_state = State::Unconnected;
    Q_EMIT connectionFailed();
    return;
  }

  if (m_retryCount == 0) {
    qDebug().noquote() << QCoreApplication::translate("EngineLogMessages", "%1 ipc client connecting to server: %2")
                              .arg(m_typeName, m_socketName);
  } else {
    qDebug().noquote(
    ) << QCoreApplication::translate("EngineLogMessages", "%1 ipc client retrying connection, attempt: %2")
             .arg(m_typeName, QString::number(m_retryCount + 1));
  }

  m_state = State::Connecting;
  m_retryCount++;

  m_handshakeTimer.start(kHandshakeTimeoutMs);
  m_socket->connectToServer(m_socketName);
}

void IpcClient::handleConnected()
{
  if (m_state != State::Connecting)
    return;

  // The desktop and service now run the same image. Verify the daemon's
  // process against the Service Control Manager before giving it the token.
  bool trusted = verifyServerIsTrusted(m_socket, m_serverExecutable);
#ifdef Q_OS_WIN
  if (trusted && !synergy::runtime::isIsolatedRuntime() && m_typeName == QStringLiteral("daemon"))
    trusted = isRegisteredDaemonPeer(m_socket);
#endif
  if (!trusted) {
    qWarning().noquote(
    ) << QCoreApplication::translate("GuiLogMessages", "%1 ipc server failed peer verification, refusing to send hello")
             .arg(m_typeName);
    disconnectFromServer();
    Q_EMIT connectionFailed();
    return;
  }
  // kVersion already carries the build metadata.
  const auto versionId = QString::fromUtf8(kVersion);
  const auto token = synergy::readIpcToken(m_socketName);
  m_socket->write(QStringLiteral("hello=%1 %2\n").arg(versionId, token).toUtf8());
  qDebug().noquote() << QCoreApplication::translate("EngineLogMessages", "%1 ipc client sent hello with version: %2")
                            .arg(m_typeName, versionId);
}

void IpcClient::scheduleRetry()
{
  // linear backoff (0ms, 200ms, 400ms) so a missing server does not
  // burn all attempts in a single event-loop turn
  m_retryTimer.start(kRetryBackoffMs * m_retryCount);
}

void IpcClient::disconnectFromServer()
{
  m_retryTimer.stop();
  m_handshakeTimer.stop();
  m_readBuffer.clear();
  m_state = State::Disconnecting;
  qDebug().noquote(
  ) << QCoreApplication::translate("EngineLogMessages", "%1 ipc client disconnecting from server").arg(m_typeName);
  m_socket->disconnectFromServer();
  m_state = State::Unconnected;
}

void IpcClient::handleDisconnected()
{
  if (m_state == State::Connecting) {
    m_state = State::Unconnected;
    m_handshakeTimer.stop();
    m_readBuffer.clear();
    scheduleRetry();
    return;
  }

  qDebug().noquote(
  ) << QCoreApplication::translate("EngineLogMessages", "%1 ipc client disconnected from server").arg(m_typeName);
  const auto wasConnected = m_state == State::Connected;
  m_state = State::Unconnected;

  if (wasConnected) {
    Q_EMIT connectionFailed();
  }
}

void IpcClient::handleErrorOccurred()
{
  if (m_state == State::Connecting) {
    qWarning().noquote() << QCoreApplication::translate("GuiLogMessages", "%1 ipc client failed to connect: %2")
                                .arg(m_typeName, m_socket->errorString());
    disconnectFromServer();
    scheduleRetry();
    return;
  }

  qWarning().noquote() << QCoreApplication::translate("GuiLogMessages", "%1 ipc client error: %2")
                              .arg(m_typeName, m_socket->errorString());

  if (m_state == State::Connected) {
    disconnectFromServer();
    Q_EMIT connectionFailed();
  }
}

void IpcClient::handleReadyRead()
{
  QByteArray data = m_readBuffer + m_socket->readAll();
  m_readBuffer.clear();

  while (data.contains('\n')) {
    const auto index = data.indexOf('\n');
    const auto message = QString::fromUtf8(data.left(index));
    data.remove(0, index + 1);

    qDebug().noquote(
    ) << QCoreApplication::translate("EngineLogMessages", "%1 ipc client message: %2").arg(m_typeName, message);
    const auto parts = splitIpcMessage(message);
    if (parts.isEmpty()) {
      qWarning().noquote() << QCoreApplication::translate("GuiLogMessages", "%1 ipc client got invalid message: %2")
                                  .arg(m_typeName, message);
      continue;
    }

    if (m_state == State::Connecting) {
      handleHandshakeMessage(parts);
      if (m_state == State::Unconnected)
        return;
      continue;
    }

    if (m_state != State::Connected)
      return;

    if (parts.at(0) == QStringLiteral("bye")) {
      qDebug().noquote(
      ) << QCoreApplication::translate("EngineLogMessages", "%1 ipc server is shutting down").arg(m_typeName);
      disconnectFromServer();
      Q_EMIT serverShutdown();
      return;
    }

    processCommand(parts.at(0), parts);
  }

  if (!data.isEmpty()) {
    m_readBuffer = data;
  }
}

void IpcClient::handleHandshakeMessage(const QStringList &parts)
{
  if (parts.at(0) == QStringLiteral("error")) {
    const auto detail = parts.size() >= 2 ? parts.at(1) : QStringLiteral("unknown");
    qCritical().noquote(
    ) << QCoreApplication::translate("GuiLogMessages", "%1 ipc server rejected connection: %2").arg(m_typeName, detail);
    disconnectFromServer();
    Q_EMIT connectionFailed();
    return;
  }

  // Divergence from upstream: kVersion already carries the build metadata; don't re-append the git sha.
  const auto versionId = QString::fromUtf8(kVersion);

  if (parts.at(0) == QStringLiteral("versionMismatch")) {
    const auto serverVersion = parts.size() >= 2 ? parts.at(1) : QStringLiteral("unknown");
    qWarning().noquote(
    ) << QCoreApplication::translate("GuiLogMessages", "%1 ipc version mismatch (client: %2, server: %3)")
             .arg(m_typeName, versionId, serverVersion);
    m_state = State::Connected;
    m_handshakeTimer.stop();
    Q_EMIT versionMismatch();
    return;
  }

  if (parts.at(0) != QStringLiteral("hello")) {
    return;
  }

  if (parts.size() < 2) {
    qCritical().noquote(
    ) << QCoreApplication::translate("GuiLogMessages", "%1 ipc server hello missing version").arg(m_typeName);
    disconnectFromServer();
    Q_EMIT connectionFailed();
    return;
  }

  const auto reply = parts.at(1);
  const auto separator = reply.indexOf(QLatin1Char(' '));
  const auto peerVersion = separator < 0 ? reply : reply.left(separator);
  const auto peerLaunchId = separator < 0 ? QString() : reply.mid(separator + 1);
  if (peerVersion != versionId || (!m_launchId.isEmpty() && peerLaunchId != m_launchId)) {
    disconnectFromServer();
    Q_EMIT connectionFailed();
    return;
  }

  m_state = State::Connected;
  m_handshakeTimer.stop();
  qDebug().noquote() << QCoreApplication::translate("EngineLogMessages", "%1 ipc client connected").arg(m_typeName);
  Q_EMIT connected();
}

void IpcClient::sendMessage(const QString &message)
{
  if (m_state != State::Connected) {
    qWarning().noquote(
    ) << QCoreApplication::translate("GuiLogMessages", "%1 cannot send command, ipc client not connected")
             .arg(m_typeName);
    return;
  }

  m_socket->write(message.toUtf8() + "\n");
  qDebug().noquote(
  ) << QCoreApplication::translate("EngineLogMessages", "%1 ipc client sent message: %2").arg(m_typeName, message);
}

void IpcClient::flushPendingWrites()
{
  m_socket->flush();
  if (m_socket->bytesToWrite() > 0) {
    constexpr int kShutdownWriteTimeoutMs = 200;
    m_socket->waitForBytesWritten(kShutdownWriteTimeoutMs);
  }
}

} // namespace synergy::gui::ipc
