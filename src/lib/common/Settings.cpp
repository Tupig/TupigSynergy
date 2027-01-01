/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 - 2026 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "Settings.h"
#include "RuntimeContext.h"

#include "LogLevel.h"
#include "NetworkProtocol.h"
#include "RuntimeLogPaths.h"
#include "app/protocol/ProtocolTypes.h"
#include "net/TlsPolicy.h"

#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QRect>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QSysInfo>

#if defined(Q_OS_MACOS)
#include <SystemConfiguration/SystemConfiguration.h>
#elif defined(Q_OS_WIN)
#include "platform/win32/WindowsDataPaths.h"

#include <optional>
#endif

namespace {
#ifdef Q_OS_WIN
bool s_windowsService = false;
bool s_windowsServiceCore = false;

QString installedAccountDirectory(const QString &root, const QString &relative)
{
  const auto parent = QDir(root).filePath(relative);
  const auto path = synergy::platform::windowsAccountDirectory(parent);
  if (path.isEmpty())
    qFatal(
        "Cannot open the private TuPig Synergy account folder in %s. Repair the Windows installation.",
        qPrintable(parent)
    );
  return path;
}
#endif

// QSysInfo::machineHostName() reports the kernel hostname. macOS derives that
// from DHCP, so on many networks the "hostname" is just the IP address (the
// computer name then reads 192.168.x.y). Prefer the human-readable Computer
// Name from System Settings > Sharing, which is what every other macOS app shows.
QString defaultComputerName()
{
#if defined(Q_OS_MACOS)
  if (CFStringRef name = SCDynamicStoreCopyComputerName(nullptr, nullptr)) {
    const QString computerName = QString::fromCFString(name);
    CFRelease(name);
    if (!computerName.isEmpty()) {
      return computerName;
    }
  }
#endif
  return QSysInfo::machineHostName();
}
} // namespace

QString Settings::userDir()
{
  const auto root = synergy::runtime::runtimeRoot();
  if (!root.isEmpty())
    return root + QStringLiteral("/user");
#if defined(Q_OS_WIN)
  if (const auto installed = synergy::platform::windowsInstallRoot(); !installed.isEmpty()) {
    if (s_windowsService)
      return installed + QStringLiteral("/user/service");
    if (s_windowsServiceCore)
      return windowsServiceInputDirectory();
    return installedAccountDirectory(installed, QStringLiteral("user/accounts"));
  }
  return QStringLiteral("%1/AppData/Roaming/%2").arg(QDir::homePath(), kAppName);
#elif defined(Q_OS_MACOS)
  return QStringLiteral("%1/Library/%2").arg(QDir::homePath(), kAppName);
#else
  return QStringLiteral("%1/.config/%2").arg(QDir::homePath(), kAppName);
#endif
}

QString Settings::systemDir()
{
  const auto root = synergy::runtime::runtimeRoot();
  if (!root.isEmpty())
    return root + QStringLiteral("/system");
#if defined(Q_OS_WIN)
  if (const auto installed = synergy::platform::windowsInstallRoot(); !installed.isEmpty())
    return installed + QStringLiteral("/user/shared");
  return QStringLiteral("%1ProgramData/%2").arg(QDir::rootPath(), kAppName);
#elif defined(Q_OS_MACOS)
  return QStringLiteral("/Library/%1").arg(kAppName);
#else
  return QStringLiteral("/etc/%1").arg(kAppName);
#endif
}

QString Settings::userSettingsFile()
{
  return QStringLiteral("%1/%2.conf").arg(userDir(), kAppName);
}

QString Settings::systemSettingsFile()
{
#ifdef Q_OS_WIN
  if (isWindowsInstalledLayout()) {
    return QStringLiteral("%1/user/defaults/%2.conf").arg(synergy::platform::windowsInstallRoot(), kAppName);
  }
#endif
  return QStringLiteral("%1/%2.conf").arg(systemDir(), kAppName);
}

Settings *Settings::instance()
{
  synergy::runtime::sealRuntimeContext();
  static Settings m;
  return &m;
}

void Settings::setSettingsFile(const QString &settingsFile)
{
  if (Settings::settingsFile() == settingsFile) {
    qDebug().noquote() << QCoreApplication::translate("EngineLogMessages", "settings file already set, skipping");
    ;
    return;
  }

  if (instance()->m_settings)
    instance()->m_settings->deleteLater();

  instance()->m_settings = new QSettings(settingsFile, QSettings::IniFormat, instance());
  instance()->m_settingsProxy->load(settingsFile);
  qInfo().noquote() << QCoreApplication::translate("EngineLogMessages", "settings file changed:")
                    << instance()->m_settings->fileName();

  instance()->upgradeSettings();
  instance()->cleanSettings();
  instance()->cleanStateSettings();
  instance()->setupComputerName();
}

void Settings::setStateFile(const QString &stateFile)
{
  if (instance()->m_stateSettings->fileName() == stateFile) {
    qDebug().noquote() << QCoreApplication::translate("EngineLogMessages", "state file already set, skipping");
    ;
    return;
  }

  if (instance()->m_stateSettings)
    instance()->m_stateSettings->deleteLater();

  instance()->m_stateSettings = new QSettings(stateFile, QSettings::IniFormat, instance());
  qInfo().noquote() << QCoreApplication::translate("EngineLogMessages", "state file changed:")
                    << instance()->m_stateSettings->fileName();
}

Settings::Settings(QObject *parent) : QObject(parent)
{
  QString fileToLoad;
  if (synergy::runtime::isIsolatedRuntime()) {
    fileToLoad = userSettingsFile();
  } else {
#ifdef Q_OS_WIN
    const auto portableFile = portableSettingsFile();
    qDebug().noquote() << QCoreApplication::translate("EngineLogMessages", "checking for portable settings file at:")
                       << portableFile;
    if (isPortableMode())
      fileToLoad = portableFile;
    else if (isWindowsInstalledLayout() && s_windowsServiceCore)
      fileToLoad = windowsServiceConfigFile();
    else if (isWindowsInstalledLayout())
      fileToLoad = userSettingsFile();
#else
    if (const auto xdgConfigHome = qEnvironmentVariable("XDG_CONFIG_HOME"); !xdgConfigHome.isEmpty())
      fileToLoad = QStringLiteral("%1/%2/%2.conf").arg(xdgConfigHome, kAppName);
#endif
    else if (QFile(userSettingsFile()).exists())
      fileToLoad = userSettingsFile();
    else if (QFile(systemSettingsFile()).exists())
      fileToLoad = systemSettingsFile();
    else
      fileToLoad = userSettingsFile();
  }

  m_settings = new QSettings(fileToLoad, QSettings::IniFormat, this);
  m_settingsProxy = std::make_shared<QSettingsProxy>();
  m_settingsProxy->load(fileToLoad);
  qInfo().noquote() << QCoreApplication::translate("EngineLogMessages", "initial settings file:")
                    << m_settings->fileName();

  auto stateFile = synergy::runtime::runtimeStateFile();
#ifdef Q_OS_WIN
  if (stateFile.isEmpty() && isWindowsInstalledLayout())
    stateFile = QDir(userDir()).filePath(QStringLiteral("%1.state").arg(kAppName));
#endif
  if (stateFile.isEmpty()) {
    const auto xdgStateHome = qEnvironmentVariable("XDG_STATE_HOME");
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    const auto stateDir = QStandardPaths::standardLocations(QStandardPaths::GenericStateLocation).at(0);
#else
    const auto stateDir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
#endif
    const auto stateBase = !xdgStateHome.isEmpty() ? xdgStateHome : stateDir;
    stateFile = QStringLiteral("%1/%2.state").arg(stateBase, kAppName);
  }
  m_stateSettings = new QSettings(stateFile, QSettings::IniFormat, this);

#ifdef Q_OS_WIN
  if (isWindowsServiceCore()) {
    m_settings->sync();
    return;
  }
#endif
  upgradeSettings();
  cleanSettings();
  cleanStateSettings();
  setupComputerName();
}

void Settings::upgradeSettings()
{
  const auto logValue = m_settings->value(Settings::Log::Level).toString();
  if (LogLevel::indexOfOption(logValue) < 0)
    m_settings->setValue(Settings::Log::Level, defaultValue(Settings::Log::Level));

  for (auto it = m_upgradedMap.cbegin(); it != m_upgradedMap.cend(); ++it) {
    const auto &oldKey = it.key();
    const auto &newKey = it.value();
    if (m_settings->contains(oldKey) && !m_settings->contains(newKey)) {
      m_settings->setValue(newKey, m_settings->value(oldKey));
    }
  }
}

void Settings::cleanSettings()
{
  const QStringList keys = m_settings->allKeys();
  for (const QString &key : keys) {
    if (key.startsWith(QStringLiteral("internalConfig/protocol")))
      m_settings->remove(key);
    if (key.startsWith(QStringLiteral("internalConfig")))
      continue;
    if (!m_validKeys.contains(key))
      m_settings->remove(key);
    // An empty blocked-combo list is a real setting: it blocks nothing.
    // Other empty values are unset and fall back to their defaults.
    if (key == Settings::Security::BlockedKeyCombos && m_settings->contains(key))
      continue;
    if (m_settings->value(key).toString().isEmpty())
      m_settings->remove(key);
  }
}

void Settings::cleanStateSettings()
{
  const QStringList keys = m_stateKeys;
  for (const QString &key : keys) {
    if (!m_stateKeys.contains(key))
      m_stateSettings->remove(key);
    if (m_stateSettings->value(key).toString().isEmpty() && !m_stateSettings->value(key).toRect().isValid())
      m_stateSettings->remove(key);
  }
}

void Settings::setupComputerName()
{
  if (m_settings->value(Settings::Core::ComputerName).toString().isEmpty())
    m_settings->setValue(Settings::Core::ComputerName, cleanComputerName(defaultComputerName()));
}

QString Settings::cleanComputerName(const QString &name)
{
  static const auto hyphen = QStringLiteral("-");
  static const auto space = QStringLiteral(" ");
  static const auto underscore = QStringLiteral("_");
  static const auto period = QStringLiteral(".");
  static const auto nameRegex = QRegularExpression(QStringLiteral("[^\\w\\-\\.]"));

  QString cleanName = name.simplified();
  cleanName.replace(space, underscore);
  cleanName.replace(nameRegex, {});
  while (cleanName.startsWith(hyphen) || cleanName.startsWith(underscore) || cleanName.startsWith(period))
    cleanName.remove(0, 1);
  while (cleanName.endsWith(hyphen) || cleanName.endsWith(underscore) || cleanName.endsWith(period))
    cleanName.chop(1);
  if (cleanName.length() > 255) {
    cleanName.truncate(255);
    cleanName = cleanComputerName(cleanName);
  }
  return cleanName;
}

QVariant Settings::defaultValue(const QString &key)
{
  if ((key == Log::File || key == Log::ToFile || key == Log::Level || key == Log::GuiDebug || key == Daemon::LogLevel
      ) &&
      !synergy::runtime::isIsolatedRuntime() && synergy::usesManagedRuntimeLogs()) {
    if (key == Log::File)
      return synergy::managedRuntimeLogDirectory(synergy::RuntimeLogRole::Core);
    if (key == Log::ToFile || key == Log::GuiDebug)
      return true;
    return LogLevel::toOption(LogLevel::Level::Debug);
  }

  if (m_defaultFalseValues.contains(key))
    return false;

  if (m_defaultTrueValues.contains(key))
    return true;

  if (key == Security::Certificate)
    return QStringLiteral("%1/%2.pem").arg(Settings::tlsDir(), kAppId);

  if (key == Security::KeySize)
    return kMinimumRsaBits;

  // Ctrl+Alt+Delete. Users who need the remote secure-attention sequence remove this entry.
  if (key == Security::BlockedKeyCombos)
    return QStringList{QStringLiteral("0xEFFF:0x0006")};

  if (key == Log::File) {
    const auto root = synergy::runtime::runtimeRoot();
#ifdef Q_OS_WIN
    if (root.isEmpty()) {
      if (const auto installed = synergy::platform::windowsInstallRoot(); !installed.isEmpty()) {
        if (s_windowsService || s_windowsServiceCore)
          return installed + QStringLiteral("/logs/service/synergy-daemon.log");
        const auto logs = installedAccountDirectory(installed, QStringLiteral("logs/accounts"));
        return QDir(logs).filePath(QStringLiteral("synergy.log"));
      }
    }
#endif
    return root.isEmpty() ? QStringLiteral("%1/%2.log").arg(QDir::homePath(), kAppId)
                          : root + QStringLiteral("/logs/app.log");
  }

  if (key == Log::Level)
    return QVariant::fromValue(LogLevel::Level::Info).toString();

  if (key == Daemon::Elevate)
    return !Settings::isPortableMode();

  if (key == Server::ExternalConfigFile)
    return QStringLiteral("%1/%2-server.conf").arg(Settings::settingsPath(), kAppId);

  if (key == Core::Port)
    return static_cast<int>(kDefaultPort);

  if (key == Server::ClipboardSize)
    return 3; // MiB

  if (key == Core::ProcessMode) {
#ifdef Q_OS_WIN
    if (!Settings::isPortableMode())
      return Settings::ProcessMode::Service;
#endif
    return Settings::ProcessMode::Desktop;
  }

  if (key == Daemon::LogFile) {
#ifdef Q_OS_WIN
    if (isWindowsInstalledLayout())
      return synergy::platform::windowsInstallRoot() + QStringLiteral("/logs/service/synergy-daemon.log");
#endif
    return QStringLiteral("%1/%2-daemon.log").arg(Settings::settingsPath(), kAppId);
  }

  if (key == Client::YScrollScale || key == Client::XScrollScale)
    return 1.0;

  if (key == Server::Protocol)
    return QVariant::fromValue(NetworkProtocol::Synergy);

  return QVariant();
}

QSettingsProxy &Settings::proxy()
{
  return *instance()->m_settingsProxy;
}

void Settings::save(bool emitSaving)
{
#ifdef Q_OS_WIN
  if (isWindowsServiceCore())
    return;
#endif
  if (emitSaving)
    Q_EMIT instance()->serverSettingsChanged();
  instance()->m_settings->sync();
  instance()->m_stateSettings->sync();
}

QStringList Settings::validKeys()
{
  return Settings::m_validKeys;
}

QString Settings::serverConfigFile()
{
#ifdef Q_OS_WIN
  if (isWindowsServiceCore())
    return windowsServiceLayoutFile();
#endif
  bool useExt = value(Server::ExternalConfig).toBool();
  return useExt ? value(Server::ExternalConfigFile).toString() : defaultValue(Server::ExternalConfigFile).toString();
}

bool Settings::isServerConfigFileReadable()
{
  auto file = QFile(serverConfigFile());
  return file.open(QFile::ReadOnly);
}

bool Settings::isWritable()
{
  return instance()->m_settings->isWritable();
}

bool Settings::isPortableMode()
{
  if (synergy::runtime::isIsolatedRuntime())
    return false;
  // The portable archive ships a marker instead of the settings file so that
  // extracting an update over an existing folder cannot overwrite the user's
  // configuration. Installs created before the marker keep working through the
  // settings file check.
  static const auto marker =
      QStringLiteral("%1/settings/%2.portable").arg(QCoreApplication::applicationDirPath(), kAppId);
  return QFile(portableSettingsFile()).exists() || QFile(marker).exists();
}

#ifdef Q_OS_WIN
bool Settings::isWindowsInstalledLayout()
{
  return !synergy::runtime::isIsolatedRuntime() && !synergy::platform::windowsInstallRoot().isEmpty();
}

bool Settings::isWindowsServiceCore()
{
  return s_windowsServiceCore && isWindowsInstalledLayout();
}

void Settings::setWindowsServiceMode()
{
  s_windowsService = true;
}

void Settings::setWindowsServiceCoreMode()
{
  s_windowsServiceCore = true;
}

QString Settings::windowsServiceConfigFile()
{
  return QDir(windowsServiceInputDirectory()).filePath(QStringLiteral("core.conf"));
}

QString Settings::windowsServiceInputDirectory()
{
  return QDir(systemDir()).filePath(QStringLiteral("service-input"));
}

QString Settings::windowsServiceLayoutFile()
{
  return QDir(windowsServiceInputDirectory()).filePath(QStringLiteral("server.conf"));
}

QString Settings::windowsServiceCertificateFile()
{
  return QDir(windowsServiceInputDirectory()).filePath(QStringLiteral("synergy.pem"));
}
#endif

QString Settings::settingsFile()
{
  return QFileInfo(instance()->m_settings->fileName()).absoluteFilePath();
}

QString Settings::settingsPath()
{
  if (synergy::runtime::isIsolatedRuntime())
    return QFileInfo(instance()->m_settings->fileName()).absolutePath();
#ifdef Q_OS_WIN
  if (!isPortableMode())
    return systemDir();
#endif

  return QFileInfo(instance()->m_settings->fileName()).absolutePath();
}

QString Settings::tlsDir()
{
  return QStringLiteral("%1/tls").arg(instance()->settingsPath());
}

QString Settings::tlsTrustedServersDb()
{
  return QFileInfo(QStringLiteral("%1/trusted-servers").arg(instance()->tlsDir())).absoluteFilePath();
}

QString Settings::tlsTrustedClientsDb()
{
  return QFileInfo(QStringLiteral("%1/trusted-clients").arg(instance()->tlsDir())).absoluteFilePath();
}

QString Settings::logLevelText()
{
  return Settings::value(Log::Level).toString();
}

void Settings::setValue(const QString &key, const QVariant &value)
{
  if ((key == Log::File || key == Log::ToFile) && !synergy::runtime::isIsolatedRuntime() &&
      synergy::usesManagedRuntimeLogs()) {
    return;
  }
#ifdef Q_OS_WIN
  if (isWindowsServiceCore() || ((key == Log::File || key == Daemon::LogFile) && isWindowsInstalledLayout()))
    return;
#endif
  const bool useState = Settings::m_stateKeys.contains(key) && !instance()->isPortableMode();
  auto settings = useState ? instance()->m_stateSettings : instance()->m_settings;

  if (settings->value(key) == value)
    return;

  if (!value.isValid())
    settings->remove(key);
  else {
    if (key == Settings::Core::ComputerName)
      settings->setValue(key, cleanComputerName(value.toString()));
    else
      settings->setValue(key, value);
  }

  settings->sync();
  Q_EMIT instance()->settingsChanged(key);
}

QVariant Settings::value(const QString &key)
{
#ifdef Q_OS_WIN
  // The service child logs to its parent over stdout. Never let a user setting
  // make that privileged process open or rotate an externally chosen path.
  if (isWindowsInstalledLayout()) {
    if (key == Log::ToFile && s_windowsServiceCore)
      return false;
    if (key == Security::Certificate && s_windowsServiceCore)
      return windowsServiceCertificateFile();
    if (key == Log::File || key == Daemon::LogFile)
      return defaultValue(key);
  }
#endif
  if ((key == Log::File || key == Log::ToFile) && !synergy::runtime::isIsolatedRuntime() &&
      synergy::usesManagedRuntimeLogs()) {
    return defaultValue(key);
  }
  // QSettings can reopen its backing file when another process changes it.
  // Keep the managed input stable for each actual read by the service core.
#ifdef Q_OS_WIN
  std::optional<synergy::platform::WindowsServiceInputPin> pinnedInput;
  if (isWindowsServiceCore()) {
    if (Settings::m_stateKeys.contains(key))
      return defaultValue(key);
    pinnedInput.emplace(windowsServiceConfigFile());
    if (!pinnedInput->isValid())
      qFatal("Cannot safely read the managed Windows service configuration.");
  }
#endif
  const bool useState = Settings::m_stateKeys.contains(key) && !instance()->isPortableMode();
  auto settings = useState ? instance()->m_stateSettings : instance()->m_settings;
  return settings->value(key, defaultValue(key));
}

bool Settings::contains(const QString &key)
{
#ifdef Q_OS_WIN
  std::optional<synergy::platform::WindowsServiceInputPin> pinnedInput;
  if (isWindowsServiceCore()) {
    if (Settings::m_stateKeys.contains(key))
      return false;
    pinnedInput.emplace(windowsServiceConfigFile());
    if (!pinnedInput->isValid())
      qFatal("Cannot safely read the managed Windows service configuration.");
  }
#endif
  const bool useState = Settings::m_stateKeys.contains(key) && !instance()->isPortableMode();
  auto settings = useState ? instance()->m_stateSettings : instance()->m_settings;
  return settings->contains(key);
}

void Settings::restoreDefaultSettings()
{
  for (const auto &key : m_validKeys) {
    instance()->setValue(key, defaultValue(key));
  }
}

QString Settings::portableSettingsFile()
{
  static const auto filename =
      QStringLiteral("%1/settings/%2.conf").arg(QCoreApplication::applicationDirPath(), kAppName);
  return QFileInfo(filename).absoluteFilePath();
}
