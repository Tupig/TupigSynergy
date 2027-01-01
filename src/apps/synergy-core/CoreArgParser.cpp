/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "CoreArgParser.h"
#include "CoreArgs.h"

#include "ProtocolTypes.h"
#include "common/Constants.h"
#include "common/Settings.h"
#include "common/VersionInfo.h"

#include <QCoreApplication>
#include <QUuid>

#if defined(Q_OS_WIN)
#include "platform/win32/WindowsDataPaths.h"

#include <optional>

namespace {
const auto kServiceLaunchIdOption = QCommandLineOption(QStringLiteral("service-launch-id"), {}, QStringLiteral("id"));
const auto kServiceLaunchOption = QCommandLineOption(QStringLiteral("service-launch"));
} // namespace
#endif

const QString CoreArgParser::s_headerText = QStringLiteral("%1: %2\n").arg(kCoreBinName, kDisplayVersion);

CoreArgParser::CoreArgParser(const QStringList &args)
{
  m_parser.setApplicationDescription(kAppDescription);
  m_parser.addPositionalArgument("coremode", "The mode to start in either: server or client", "coremode");

  m_parser.addOptions(CoreArgs::options);
#if defined(Q_OS_WIN)
  auto launchIdOption = kServiceLaunchIdOption;
  launchIdOption.setFlags(QCommandLineOption::HiddenFromHelp);
  m_parser.addOption(launchIdOption);
  auto serviceOption = kServiceLaunchOption;
  serviceOption.setFlags(QCommandLineOption::HiddenFromHelp);
  m_parser.addOption(serviceOption);
#endif
  m_parser.setSingleDashWordOptionMode(QCommandLineParser::ParseAsLongOptions);
  m_parser.setOptionsAfterPositionalArgumentsMode(QCommandLineParser::ParseAsOptions);
  m_parser.parse(args);

  m_helpText = m_parser.helpText().replace("<executable_name>", kCoreBinName);
  m_helpText.replace("[options] coremode", "coremode [options]");

  m_singleInstance = !m_parser.isSet(CoreArgs::multiInstanceOption);
}

bool CoreArgParser::parse()
{
  auto posArgs = m_parser.positionalArguments();
  if (posArgs.isEmpty())
    return false;

  const QString mode = posArgs.takeFirst();
  m_serverMode = (mode.compare("server", Qt::CaseInsensitive) == 0);
  m_clientMode = (mode.compare("client", Qt::CaseInsensitive) == 0);

  if (!m_clientMode && !m_serverMode)
    return false;

#ifdef Q_OS_WIN
  std::optional<synergy::platform::WindowsServiceInputPin> pinnedInput;
  if (Settings::isWindowsInstalledLayout() && !serviceLaunchId().isEmpty()) {
    const auto path = m_parser.value(CoreArgs::configOption);
    if (path == Settings::windowsServiceConfigFile())
      pinnedInput.emplace(path);
    if (!pinnedInput || !pinnedInput->isValid()) {
      qCritical().noquote(
      ) << QCoreApplication::translate("EngineLogMessages", "Cannot open the managed Windows service configuration.");
      ;
      return false;
    }
  }
#endif
  if (m_parser.isSet(CoreArgs::configOption)) {
    Settings::setSettingsFile(m_parser.value(CoreArgs::configOption));
  }
  return true;
}

QString CoreArgParser::helpText() const
{
  return QStringLiteral("%1%2").arg(s_headerText, m_helpText);
}

QString CoreArgParser::versionText() const
{
  const static auto vString = QStringLiteral("%1 v%2, protocol v%3.%4\n%5\n");
  return vString.arg(
      kCoreBinName, kDisplayVersion, QString::number(kProtocolMajorVersion), QString::number(kProtocolMinorVersion),
      kCopyright
  );
}

QString CoreArgParser::errorText() const
{
  return m_parser.errorText();
}

bool CoreArgParser::help() const
{
  return m_parser.isSet(CoreArgs::helpOption);
}

bool CoreArgParser::version() const
{
  return m_parser.isSet(CoreArgs::versionOption);
}

bool CoreArgParser::serverMode() const
{
  return m_serverMode;
}

bool CoreArgParser::clientMode() const
{
  return m_clientMode;
}

bool CoreArgParser::singleInstanceOnly() const
{
  return m_singleInstance;
}

QString CoreArgParser::serviceLaunchId() const
{
#if defined(Q_OS_WIN)
  const auto text = m_parser.value(kServiceLaunchIdOption);
  const QUuid id(text);
  if (!id.isNull() && id.toString(QUuid::WithoutBraces) == text)
    return text;
#endif
  return {};
}

bool CoreArgParser::isServiceLaunch() const
{
#if defined(Q_OS_WIN)
  return m_parser.isSet(kServiceLaunchOption) || !serviceLaunchId().isEmpty();
#else
  return false;
#endif
}
