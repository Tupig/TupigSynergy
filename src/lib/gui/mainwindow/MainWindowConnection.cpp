/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Deskflow Developers
 * SPDX-FileCopyrightText: (C) 2024 - 2026 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-FileCopyrightText: (C) 2012 - 2024 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2008 Volker Lanz <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MainWindow.h"
#include "MainWindowDesign.h"

#include "Diagnostic.h"
#include "StyleUtils.h"

#include "dialogs/AboutDialog.h"
#include "dialogs/ClientConfigDialog.h"
#include "dialogs/FingerprintDialog.h"
#include "dialogs/ServerConfigDialog.h"
#include "dialogs/SettingsDialog.h"

#include "common/PlatformInfo.h"
#include "common/Settings.h"
#include "common/UrlConstants.h"
#include "common/VersionInfo.h"
#include "gui/Messages.h"
#include "gui/TlsUtility.h"
#include "gui/core/CoreProcess.h"
#include "gui/ipc/DaemonIpcClient.h"
#include "gui/widgets/LogPanel.h"
#include "net/FingerprintDatabase.h"
#include "net/TlsPolicy.h"
#include "widgets/StatusBar.h"

#ifdef SYNERGY_EXTRA_HEADER
#include "app/hooks/gui_hook.h"
#endif

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QCursor>
#include <QDebug>
#include <QDesktopServices>
#include <QFileDialog>
#include <QHideEvent>
#include <QHostAddress>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScreen>
#include <QScrollBar>
#include <QShowEvent>
#include <QVariant>

#include <memory>
#include <thread>

#if defined(Q_OS_MACOS)
#include "platform/macos/OSXSDKHeaders.h"
#endif

using namespace synergy::gui;

namespace {

//! Set a busy cursor without using the platform system-cursor image.
/*!
Qt 6.11's Cocoa wait cursor builds a null QImage on macOS 26/27 and crashes in
CGImageCreate. A valid transparent pixmap keeps the window marked busy without
that platform path; other platforms keep the native wait cursor.
*/
void setBusyCursor()
{
#if defined(Q_OS_MACOS)
  QPixmap pixmap(16, 16);
  pixmap.fill(Qt::transparent);
  QApplication::setOverrideCursor(QCursor(pixmap));
#else
  QApplication::setOverrideCursor(Qt::WaitCursor);
#endif
}

//! 让 QLabel 能按分隔符断行显示文件路径。
/*!
QLabel 只在空白处换行，所以像 `C:/ProgramData/TuPig Synergy/synergy-server.conf`
这样的路径会把自己最长的一段连续字符（`C:/ProgramData/TuPig`）当成标签最小宽度，
把对话框撑出窗口。在每个分隔符后插一个零宽空格，视觉上不变，但每个目录边界都成了
可断行点。
*/
QString breakablePath(const QString &path)
{
  static const auto zeroWidthSpace = QChar(0x200B);
  QString result;
  result.reserve(path.size() + 8);
  for (const auto character : path) {
    result.append(character);
    if (character == QLatin1Char('/') || character == QLatin1Char('\\'))
      result.append(zeroWidthSpace);
  }
  return result;
}

} // namespace

void MainWindow::coreProcessError(CoreProcess::Error error)
{
  if (error == CoreProcess::Error::AddressMissing) {
    showPage(new QMessageBox(
        QMessageBox::Warning, tr("Address missing"),
        tr("Please enter the hostname or IP address of the other computer."), QMessageBox::Ok, this
    ));
  } else if (error == CoreProcess::Error::StartFailed) {
    show();
    auto message = tr("The Core executable could not be started.\n"
                      "Please check if you have sufficient permissions to run %1.")
#ifdef Q_OS_WIN
                       .arg(kWindowsAppBinName);
#else
                       .arg(kCoreBinName);
#endif

    if (Settings::value(Settings::Core::CoreMode) == Settings::CoreMode::Server) {
      const auto mode = Settings::value(Settings::Server::ExternalConfig).toBool() ? tr("read") : tr("read and write");
      message.append(tr("\nAdditionally, check you are able to %1 the server config file: %2")
                         .arg(mode, breakablePath(Settings::serverConfigFile())));
    }
    showPage(new QMessageBox(QMessageBox::Warning, kAppName, message, QMessageBox::Ok, this));
  } else if (error == CoreProcess::Error::ServiceStartFailed) {
    // 后台服务把失败原因报上来了，比通用的「权限不足」有用得多。
    show();
    const auto reason = m_coreProcess.serviceStartFailure();
    showPage(new QMessageBox(
        QMessageBox::Warning, kAppName, tr("The background service could not start the core.\n\n%1").arg(reason),
        QMessageBox::Ok, this
    ));
  }
}

void MainWindow::startCore(CoreStartSource source)
{
  // Only an explicit Start should ask macOS to show its permission prompt.
#if defined(Q_OS_MACOS)
  // The permission database matches on the code signature. Logging the identity
  // here is what makes "the prompt appeared again" diagnosable: if the identity
  // changed, the system no longer recognises the earlier grant.
  qInfo().noquote() << tr("macOS signing identity before the sharing engine started: %1")
                            .arg(osxSigningIdentity());
  if (!checkOSXAccessibilityPermission(source == CoreStartSource::Manual)) {
    qWarning().noquote() << tr("macOS denied Accessibility to the app before the sharing engine started (version %1).")
                                .arg(QCoreApplication::applicationVersion());
    return;
  }
#endif

#ifdef SYNERGY_EXTRA_HEADER
  if (!synergy::hooks::onCoreStart()) {
    return;
  }
#endif

  if (source == CoreStartSource::Manual)
    clearDeclinedPeerFingerprints();

  m_actionStartCore->setEnabled(false);
  m_actionRestartCore->setEnabled(true);

  m_coreProcess.start();
}

void MainWindow::stopCore()
{
  qDebug().noquote() << QCoreApplication::translate("GuiLogMessages", "Stopping the sharing engine");
  m_coreProcess.stop();
  toggleCanRunCore(canRunCore());
}

void MainWindow::handleLogLine(const QString &line)
{
  m_logDock->appendLine(line);
}

void MainWindow::handleUnrecognisedClient(const QString &clientName)
{
  if (m_ignoredClients.contains(clientName)) {
    qDebug().noquote() << QCoreApplication::translate("GuiLogMessages", "Ignoring client: %1").arg(clientName);
    return;
  }

  if (m_newClientPromptShowing || m_serverConfigDialogVisible)
    return;

  if (Settings::value(Settings::Server::ExternalConfig).toBool())
    return;

  if (m_serverConfig.isFull() || m_serverConfig.screenExists(clientName))
    return;

  m_newClientPromptShowing = true;

  const bool authenticated = Settings::value(Settings::Security::TlsEnabled).toBool() &&
                             Settings::value(Settings::Security::CheckPeers).toBool();
  auto *prompt = new QMessageBox(this);
  prompt->setWindowTitle(tr("%1 - New Client").arg(kAppName));
  prompt->setTextFormat(Qt::PlainText);
  if (authenticated) {
    prompt->setText(
        tr("A new client called '%1' has been accepted. You'll need to add it to your server's screen layout.")
            .arg(clientName)
    );
    prompt->setStandardButtons(QMessageBox::Ok);
  } else {
    prompt->setText(tr("A new client called '%1' wants to connect").arg(clientName));
    prompt->addButton(tr("Ignore"), QMessageBox::RejectRole);
    prompt->addButton(tr("Add client"), QMessageBox::AcceptRole);
  }
  connect(prompt, &QDialog::finished, this, [this, prompt, clientName, authenticated](int result) {
    const bool accepted = authenticated ? result == QMessageBox::Ok
                                        : prompt->buttonRole(prompt->clickedButton()) == QMessageBox::AcceptRole;
    if (accepted) {
      QTimer::singleShot(0, this, [this, clientName] {
        m_newClientPromptShowing = false;
        if (m_coreProcess.mode() == CoreMode::Server && !m_serverConfig.screenExists(clientName) &&
            !m_serverConfig.isFull() && !Settings::value(Settings::Server::ExternalConfig).toBool())
          serverConnectionConfigureClient(clientName);
      });
    } else {
      m_newClientPromptShowing = false;
      m_ignoredClients.insert(clientName);
    }
  });
  showPage(prompt);
}

void MainWindow::handleConnectionRefused(synergy::core::ConnectionRefusal reason)
{
  if (reason != synergy::core::ConnectionRefusal::AlreadyConnected)
    return;

  if (!isVisible() || m_clientErrorVisible)
    return;

  m_clientErrorVisible = true;
  showAndActivate();

  const auto address = Settings::value(Settings::Client::RemoteHost).toString();
  auto *message = new QMessageBox(
      QMessageBox::Warning, tr("%1 Connection Error").arg(kAppName),
      tr("<p>Failed to connect to the server '%1'.</p>"
         "<p>A Client with your name is already connected to the server.</p>"
         "Please ensure that you're using a unique name and that only a "
         "single instance of the client process is running.</p>")
          .arg(address.toHtmlEscaped()),
      QMessageBox::Ok, this
  );
  connect(message, &QDialog::finished, this, [this] { m_clientErrorVisible = false; });
  showPage(message);
}

void MainWindow::handleMissingKeyboardLayouts(const QString &layouts)
{
  if (Settings::value(Settings::Gui::IgnoreMissingKeyboardLayouts).toBool())
    return;

  auto *msgBox = new QMessageBox(this);
  msgBox->setIcon(QMessageBox::Warning);
  msgBox->setWindowTitle(tr("Missing Keyboard Layouts"));
  msgBox->setText(tr("<p>Keyboard layout support requires matching layouts on all computers. "
                     "The following layouts from the other computer are not installed on this computer:</p>"
                     "<p><b>%1</b></p>"
                     "<p>Please install them to enable support for these layouts.</p>")
                      .arg(layouts.toHtmlEscaped()));

  auto *checkBox = new QCheckBox(tr("Don't show this again"), msgBox);
  msgBox->setCheckBox(checkBox);
  connect(msgBox, &QDialog::finished, this, [checkBox] {
    if (checkBox->isChecked())
      Settings::setValue(Settings::Gui::IgnoreMissingKeyboardLayouts, true);
  });
  showPage(msgBox);
}

void MainWindow::clearDeclinedPeerFingerprints()
{
  const auto mode = m_coreProcess.mode();
  if (mode == CoreMode::Client)
    m_serverFingerprintPrompts.declined.clear();
  else if (mode == CoreMode::Server)
    m_clientFingerprintPrompts.declined.clear();
}

void MainWindow::handlePeerFingerprint(const QString &fingerprint)
{
  const auto sha256Text = QString(fingerprint).remove(':');
  const Fingerprint sha256 = {QCryptographicHash::Sha256, QByteArray::fromHex(sha256Text.toLatin1())};

  const bool isClient = m_coreProcess.mode() == CoreMode::Client;
  auto *prompts = isClient ? &m_serverFingerprintPrompts : &m_clientFingerprintPrompts;
  if (prompts->pending.contains(sha256Text) || prompts->declined.contains(sha256Text)) {
    qDebug().noquote() << QCoreApplication::translate("GuiLogMessages", "Fingerprint prompt already handled");
    return;
  }

  const auto databasePath = trustedFingerprintDatabase();
  FingerprintDatabase db;
  db.read(databasePath);

  if (db.isTrusted(sha256)) {
    qDebug().noquote() << QCoreApplication::translate("GuiLogMessages", "The fingerprint is already trusted");
    return;
  }

  prompts->pending.insert(sha256Text);
  if (isClient)
    m_coreProcess.stop();

  const auto mode = isClient ? FingerprintDialogMode::Client : FingerprintDialogMode::Server;
  const auto remoteHost = Settings::value(Settings::Client::RemoteHost).toString();
  auto *dialog = new FingerprintDialog(this, m_fingerprint, mode, sha256);
  connect(
      dialog, &QDialog::finished, this,
      [this, sha256, sha256Text, prompts, isClient, databasePath, remoteHost](int result) {
        if (result != QDialog::Accepted) {
          prompts->declined.insert(sha256Text);
          prompts->pending.remove(sha256Text);
          return;
        }

        // 绑定显示时的信任库；并重新读取以免覆盖另一条已确认的指纹。
        FingerprintDatabase current;
        current.read(databasePath);
        current.addTrusted(sha256);
        const bool saved = current.write(databasePath);
        if (!saved)
          prompts->declined.insert(sha256Text);
        prompts->pending.remove(sha256Text);

        if (!saved) {
          qCritical().noquote() << QCoreApplication::translate("GuiLogMessages", "unable to write fingerprint to db:")
                                << databasePath;
          m_coreProcess.stop();
          return;
        }
        if (isClient && m_coreProcess.mode() == CoreMode::Client &&
            Settings::value(Settings::Client::RemoteHost).toString() == remoteHost)
          m_coreProcess.start();
      }
  );
  showPage(dialog);
}

void MainWindow::updateStatus()
{
  using enum ProcessState;
  const auto connection = m_coreProcess.connectionState();
  const auto process = m_coreProcess.processState();
  const bool isServer = (m_coreProcess.mode() == CoreMode::Server);
  if (process != Stopped && !ui->lineEditName->isHidden())
    cancelHostNameEdit();
  ui->btnEditName->setVisible(process == Stopped && ui->lineEditName->isHidden());
  ui->btnEditName->setEnabled(Settings::isWritable());
  if (process == Stopped || process == Started)
    updateNetworkInfo();
  m_statusBar->setStatus(connection, process, isServer);
}

void MainWindow::coreProcessStateChanged(ProcessState state)
{
  using enum ProcessState;
  updateStatus();
  if (state == Started) {
    qDebug().noquote() << QCoreApplication::translate("GuiLogMessages", "Remembering that sharing was started");
    Settings::setValue(Settings::Gui::AutoStartCore, true);
  }

  if (state == Started || state == Starting || state == RetryPending) {
    disconnect(ui->btnToggleCore, &QPushButton::clicked, m_actionStartCore, &QAction::trigger);
    connect(ui->btnToggleCore, &QPushButton::clicked, m_actionStopCore, &QAction::trigger, Qt::UniqueConnection);

    ui->btnRestartCore->setEnabled(true);
    m_actionStartCore->setEnabled(false);
    m_actionRestartCore->setEnabled(true);
    m_actionStopCore->setEnabled(true);

    if (state == Starting) {
#ifdef Q_OS_MACOS
      m_resumeSharingAfterUpdate = false;
#endif
      saveSettings();
    }

  } else {
    disconnect(ui->btnToggleCore, &QPushButton::clicked, m_actionStopCore, &QAction::trigger);
    connect(ui->btnToggleCore, &QPushButton::clicked, m_actionStartCore, &QAction::trigger, Qt::UniqueConnection);

    ui->btnRestartCore->setEnabled(false);
    m_actionStartCore->setEnabled(canRunCore());
    m_actionRestartCore->setEnabled(false);
    m_actionStopCore->setEnabled(false);
  }
  updateModeControlLabels();
  toggleCanRunCore(canRunCore());
}

void MainWindow::coreConnectionStateChanged(ConnectionState state)
{
  qDebug().noquote() << QCoreApplication::translate("GuiLogMessages", "Sharing connection state changed: %1")
                            .arg(static_cast<int>(state));

  updateStatus();

  // always assume connection is not secure when connection changes
  // to anything except connected. the only way the padlock shows is
  // when the correct TLS version string is detected.
  if (state != ConnectionState::Connected) {
    secureSocket(false);
  } else if (isVisible()) {
    showFirstConnectedMessage();
  }
}

void MainWindow::serverBindAddressChanged(const QString &address)
{
  if (m_coreProcess.mode() != CoreMode::Server || (!address.isEmpty() && !m_coreProcess.isStarted()) ||
      address == m_serverBindAddress)
    return;
  m_serverBindAddress = address;
  updateNetworkInfo();

  const QHostAddress boundAddress(address);
  if (boundAddress.isNull() || boundAddress.isLoopback() ||
      Settings::value(Settings::Gui::ShownServerFirstStartMessage).toBool())
    return;
  // The core reports the address only after the listener starts successfully.
  Settings::setValue(Settings::Gui::ShownServerFirstStartMessage, true);
  messages::showFirstServerStartMessage(this);
}

void MainWindow::updateLocalFingerprint()
{
  m_statusBar->setBtnFingerprintVisible(TlsUtility::isEnabled() && !m_fingerprint.data.isEmpty());
}

QString MainWindow::trustedFingerprintDatabase() const
{
  const bool isClient = m_coreProcess.mode() == CoreMode::Client;
  return isClient ? Settings::tlsTrustedServersDb() : Settings::tlsTrustedClientsDb();
}

bool MainWindow::generateCertificate()
{
  const auto certificate = Settings::value(Settings::Security::Certificate).toString();
  if (!QFile::exists(certificate) && !TlsUtility::generateCertificate()) {
    return false;
  }

  m_fingerprint = {QCryptographicHash::Sha256, TlsUtility::certFingerprint()};

  updateLocalFingerprint();
  return true;
}

void MainWindow::generateCertificateAsync()
{
  m_certificateReady = false;

  // capture the inputs on the GUI thread; RSA key generation can block for
  // seconds and must not freeze window construction
  const auto keyLength = std::max(kMinimumRsaBits, Settings::value(Settings::Security::KeySize).toInt());
  const auto certPath = Settings::value(Settings::Security::Certificate).toString();

  setBusyCursor();
  QPointer<MainWindow> self(this);
  std::thread([self, keyLength, certPath] {
    const bool ok = TlsUtility::generateCertificateAt(certPath, keyLength);
    if (!self) {
      return;
    }

    QMetaObject::invokeMethod(
        self.data(),
        [self, ok] {
          if (!self) {
            return;
          }
          QApplication::restoreOverrideCursor();
          self->m_certificateReady = true;
          if (ok && TlsUtility::isCertValid()) {
            self->m_fingerprint = {QCryptographicHash::Sha256, TlsUtility::certFingerprint()};
            self->updateLocalFingerprint();
          } else {
            qCritical().noquote(
            ) << QCoreApplication::translate("GuiLogMessages", "failed to generate a tls certificate");
          }
        },
        Qt::QueuedConnection
    );
  }).detach();
}

void MainWindow::serverClientsChanged(const QStringList &clients)
{
  if (m_coreProcess.mode() != CoreMode::Server || !m_coreProcess.isStarted())
    return;
  m_statusBar->setServerClients(clients);
}

void MainWindow::daemonIpcClientConnectionFailed()
{
  if (property("daemonNoticeVisible").toBool())
    return;
  setProperty("daemonNoticeVisible", true);
  auto *message = new QMessageBox(this);
  message->setIcon(QMessageBox::Warning);
  message->setWindowTitle(tr("Background service offline"));
  auto *retry = message->addButton(tr("Retry"), QMessageBox::AcceptRole);
  message->addButton(tr("Ignore"), QMessageBox::RejectRole);
  auto *disable = message->addButton(tr("Disable"), QMessageBox::NoRole);
  message->setText(
      tr("<p>There was a problem finding the %1 background service (daemon).</p>"
         "<p>The background service makes %1 work with UAC prompts and the login screen.</p>"
         "<p>If %1 is installed, the service may have stopped. Restart it from Windows Services, then retry.</p>"
         "<p>If it was never installed, install %1 using its installer.</p>"
         "<p>Disable stops using the background service.</p>")
          .arg(kAppName)
  );
  connect(message, &QDialog::finished, this, [this, message, retry, disable] {
    setProperty("daemonNoticeVisible", false);
    if (message->clickedButton() == retry)
      m_coreProcess.retryDaemon();
    else if (message->clickedButton() == disable)
      Settings::setValue(Settings::Core::ProcessMode, Settings::ProcessMode::Desktop);
  });
  showPage(message);
}
