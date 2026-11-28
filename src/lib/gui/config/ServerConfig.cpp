/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-FileCopyrightText: (C) 2012 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2008 Volker Lanz <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "ServerConfig.h"

#include "Hotkey.h"
#include "common/Settings.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QDebug>
#include <QPushButton>
#include <QSaveFile>
#include <QTextStream>
namespace synergy::gui {

using enum ScreenConfig::Modifier;
using enum ScreenConfig::SwitchCorner;
using enum ScreenConfig::Fix;

static const struct
{
  int x;
  int y;
  const char *name;
} neighbourDirs[] = {
    {1, 0, "right"},
    {-1, 0, "left"},
    {0, -1, "up"},
    {0, 1, "down"},

};

const int serverDefaultIndex = 7;

ServerConfig::ServerConfig(int columns, int rows) : m_screens(columns), m_columns(columns), m_rows(rows)
{
  recall();
}

bool ServerConfig::save(const QString &fileName) const
{
  QString payload;
  QTextStream staging(&payload);
  staging << *this;
  staging.flush();
  if (staging.status() != QTextStream::Ok)
    return false;

  QSaveFile file(fileName);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
    return false;

  QTextStream output(&file);
  output << payload;
  output.flush();
  if (output.status() != QTextStream::Ok || file.error() != QFileDevice::NoError) {
    file.cancelWriting();
    return false;
  }
  return file.commit();
}

bool ServerConfig::isValidForSerialization() const
{
  for (const auto &screen : screens()) {
    if (screen.modifiers().size() != static_cast<int>(NumModifiers))
      return false;
    for (const int target : screen.modifiers())
      if (target < static_cast<int>(DefaultMod) || target >= static_cast<int>(NumModifiers))
        return false;
  }
  for (const auto &hotkey : hotkeys())
    for (const auto &action : hotkey.actions())
      if (!action.isValidForSerialization())
        return false;
  return true;
}

bool ServerConfig::operator==(const ServerConfig &sc) const
{
  return m_screens == sc.m_screens &&                                   //
         m_columns == sc.m_columns &&                                   //
         m_rows == sc.m_rows &&                                         //
         m_hasHeartbeat == sc.m_hasHeartbeat &&                         //
         m_heartbeat == sc.m_heartbeat &&                               //
         m_protocol == sc.m_protocol &&                                 //
         m_relativeMouseMoves == sc.m_relativeMouseMoves &&             //
         m_win32KeepForeground == sc.m_win32KeepForeground &&           //
         m_hasSwitchDelay == sc.m_hasSwitchDelay &&                     //
         m_switchDelay == sc.m_switchDelay &&                           //
         m_hasSwitchDoubleTap == sc.m_hasSwitchDoubleTap &&             //
         m_switchDoubleTap == sc.m_switchDoubleTap &&                   //
         m_switchCornerSize == sc.m_switchCornerSize &&                 //
         m_switchCorners == sc.m_switchCorners &&                       //
         m_hotkeys == sc.m_hotkeys &&                                   //
         m_defaultLockToScreenState == sc.m_defaultLockToScreenState && //
         m_disableLockToScreen == sc.m_disableLockToScreen &&           //
         m_clipboardSharing == sc.m_clipboardSharing &&                 //
         m_clipboardSharingSize == sc.m_clipboardSharingSize;
}

void ServerConfig::save(QFile &file) const
{
  QTextStream outStream(&file);
  outStream << *this;
}

void ServerConfig::setupScreens()
{
  switchCorners().clear();
  screens().clear();
  hotkeys().clear();

  // The corner arrays keep their fixed enum-defined size.
  for (int i = 0; i < static_cast<int>(NumSwitchCorners); i++)
    switchCorners() << false;

  // There must always be screen objects for each cell in the screens QList.
  // Unused screens are identified by having an empty name.
  for (int i = 0; i < numColumns() * numRows(); i++)
    addScreen(Screen());
}

void ServerConfig::commit()
{
  qDebug().noquote() << QCoreApplication::translate("GuiLogMessages", "Saving server configuration");

  settings().beginGroup("internalConfig");
  settings().remove("");

  settings().setValue("numColumns", numColumns());
  settings().setValue("numRows", numRows());

  settings().setValue("hasHeartbeat", hasHeartbeat());
  settings().setValue("heartbeat", heartbeat());
  settings().setValue("relativeMouseMoves", relativeMouseMoves());
  settings().setValue("win32KeepForeground", win32KeepForeground());
  settings().setValue("hasSwitchDelay", hasSwitchDelay());
  settings().setValue("switchDelay", switchDelay());
  settings().setValue("hasSwitchDoubleTap", hasSwitchDoubleTap());
  settings().setValue("switchDoubleTap", switchDoubleTap());
  settings().setValue("switchCornerSize", switchCornerSize());
  settings().setValue("defaultLockToScreenState", defaultLockToScreenState());
  settings().setValue("disableLockToScreen", disableLockToScreen());
  settings().setValue("clipboardSharing", clipboardSharing());
  settings().setValue("clipboardSharingSize", QVariant::fromValue(clipboardSharingSize()));

  writeSettings(settings(), switchCorners(), "switchCorner");

  settings().beginWriteArray("screens");
  for (int i = 0; i < screens().size(); i++) {
    settings().setArrayIndex(i);
    const auto &screen = screens()[i];
    screen.saveSettings(settings());
    auto screenName = Settings::value(Settings::Core::ComputerName).toString();
    if (screen.isPrimary() && screenName != screen.name()) {
      Settings::setValue(Settings::Core::ComputerName, screen.name());
    }
  }
  settings().endArray();

  settings().beginWriteArray("hotkeys");
  for (int i = 0; i < hotkeys().size(); i++) {
    settings().setArrayIndex(i);
    hotkeys()[i].saveSettings(settings().get());
  }
  settings().endArray();

  settings().endGroup();
}

void ServerConfig::recall()
{
  qDebug().noquote() << QCoreApplication::translate("GuiLogMessages", "Loading server configuration");

  settings().beginGroup("internalConfig");

  setNumColumns(settings().value("numColumns", 5).toInt());
  setNumRows(settings().value("numRows", 3).toInt());

  // we need to know the number of columns and rows before we can set up
  // ourselves
  setupScreens();

  haveHeartbeat(settings().value("hasHeartbeat", false).toBool());
  setHeartbeat(settings().value("heartbeat", 5000).toInt());
  setProtocol(networkProtocolFromValue(Settings::value(Settings::Server::Protocol)));
  setRelativeMouseMoves(settings().value("relativeMouseMoves", false).toBool());
  setWin32KeepForeground(settings().value("win32KeepForeground", false).toBool());
  haveSwitchDelay(settings().value("hasSwitchDelay", false).toBool());
  setSwitchDelay(settings().value("switchDelay", 250).toInt());
  haveSwitchDoubleTap(settings().value("hasSwitchDoubleTap", false).toBool());
  setSwitchDoubleTap(settings().value("switchDoubleTap", 250).toInt());
  setSwitchCornerSize(settings().value("switchCornerSize").toInt());
  setDefaultLockToScreenState(settings().value("defaultLockToScreenState", false).toBool());
  setDisableLockToScreen(settings().value("disableLockToScreen", false).toBool());
  setClipboardSharingSize(
      settings().value("clipboardSharingSize", (int)ServerConfig::defaultClipboardSharingSize()).toULongLong()
  );
  setClipboardSharing(settings().value("clipboardSharing", true).toBool());

  readSettings(settings(), switchCorners(), "switchCorner", false, static_cast<int>(NumSwitchCorners));

  int numScreens = settings().beginReadArray("screens");
  Q_ASSERT(numScreens <= screens().size());
  for (int i = 0; i < numScreens; i++) {
    settings().setArrayIndex(i);
    screens()[i].loadSettings(settings());
    if (getServerName() == screens()[i].name()) {
      screens()[i].markAsPrimary();
    }
  }
  settings().endArray();

  int numHotkeys = settings().beginReadArray("hotkeys");
  for (int i = 0; i < numHotkeys; i++) {
    settings().setArrayIndex(i);
    Hotkey h;
    h.loadSettings(settings().get());
    hotkeys().append(h);
  }
  settings().endArray();

  settings().endGroup();
}

int ServerConfig::adjacentScreenIndex(int idx, int deltaColumn, int deltaRow) const
{
  if (screens()[idx].isNull())
    return -1;

  // if we're at the left or right end of the table, don't find results going
  // further left or right
  if ((deltaColumn > 0 && (idx + 1) % numColumns() == 0) || (deltaColumn < 0 && idx % numColumns() == 0))
    return -1;

  int arrayPos = idx + deltaColumn + deltaRow * numColumns();

  if (arrayPos >= screens().size() || arrayPos < 0)
    return -1;

  return arrayPos;
}

QTextStream &operator<<(QTextStream &outStream, const ServerConfig &config)
{
  if (!config.isValidForSerialization()) {
    outStream.setStatus(QTextStream::WriteFailed);
    return outStream;
  }
  outStream << "section: screens" << '\n';

  for (const Screen &s : config.screens()) {
    if (!s.isNull())
      outStream << s.screensSection();
  }

  outStream << "end" << '\n' << '\n';

  outStream << "section: aliases" << '\n';

  for (const Screen &s : config.screens()) {
    if (!s.isNull())
      outStream << s.aliasesSection();
  }

  outStream << "end" << '\n' << '\n';

  outStream << "section: links" << '\n';

  for (int i = 0; const auto &screen : config.screens()) {
    if (!screen.isNull()) {
      outStream << "\t" << screen.name() << ":\n";
      for (const auto &neighbour : std::as_const(neighbourDirs)) {
        int idx = config.adjacentScreenIndex(i, neighbour.x, neighbour.y);
        if (idx != -1 && !config.screens()[idx].isNull())
          outStream << "\t\t" << neighbour.name << " = " << config.screens()[idx].name() << '\n';
      }
    }
    i++;
  }

  outStream << "end" << '\n' << '\n';

  outStream << "section: options" << '\n';

  if (config.hasHeartbeat())
    outStream << "\t" << "heartbeat = " << config.heartbeat() << '\n';

  if (config.protocol() == NetworkProtocol::Unknown)
    qCritical().noquote() << QCoreApplication::translate("GuiLogMessages", "unrecognized protocol when writing config");
  outStream << "\t" << "protocol = " << networkProtocolToOption(config.protocol()) << '\n';

  outStream << "\t"
            << "relativeMouseMoves = " << (config.relativeMouseMoves() ? "true" : "false") << '\n';
  outStream << "\t"
            << "win32KeepForeground = " << (config.win32KeepForeground() ? "true" : "false") << '\n';
  outStream << "\t"
            << "defaultLockToScreenState = " << (config.defaultLockToScreenState() ? "true" : "false") << '\n';
  outStream << "\t"
            << "disableLockToScreen = " << (config.disableLockToScreen() ? "true" : "false") << '\n';
  outStream << "\t"
            << "clipboardSharing = " << (config.clipboardSharing() ? "true" : "false") << '\n';
  outStream << "\t"
            << "clipboardSharingSize = " << config.clipboardSharingSize() << '\n';

  if (config.hasSwitchDelay())
    outStream << "\t"
              << "switchDelay = " << config.switchDelay() << '\n';

  if (config.hasSwitchDoubleTap())
    outStream << "\t"
              << "switchDoubleTap = " << config.switchDoubleTap() << '\n';

  outStream << "\t"
            << "switchCorners = none ";
  for (int i = 0; i < config.switchCorners().size(); i++)
    if (config.switchCorners()[i])
      outStream << "+" << ServerConfig::switchCornerName(i) << " ";
  outStream << '\n';

  outStream << "\t"
            << "switchCornerSize = " << config.switchCornerSize() << '\n';

  for (const Hotkey &hotkey : config.hotkeys())
    outStream << hotkey;

  outStream << "end" << '\n' << '\n';

  return outStream;
}

int ServerConfig::numScreens() const
{
  int rval = 0;

  for (const Screen &s : screens()) {
    if (!s.isNull())
      rval++;
  }

  return rval;
}

QString ServerConfig::getServerName() const
{
  return Settings::value(Settings::Core::ComputerName).toString();
}

void ServerConfig::updateServerName()
{
  for (auto &screen : screens()) {
    if (screen.isPrimary()) {
      screen.setName(Settings::value(Settings::Core::ComputerName).toString());
      break;
    }
  }
}

QString ServerConfig::configFile() const
{
  return Settings::value(Settings::Server::ExternalConfigFile).toString();
}

bool ServerConfig::useExternalConfig() const
{
  return Settings::value(Settings::Server::ExternalConfig).toBool();
}

bool ServerConfig::isFull() const
{
  bool isFull = true;

  for (const auto &screen : screens()) {
    if (screen.isNull()) {
      isFull = false;
      break;
    }
  }

  return isFull;
}

bool ServerConfig::screenExists(const QString &screenName) const
{
  bool isExists = false;

  for (const auto &screen : screens()) {
    if (!screen.isNull() && screen.name() == screenName) {
      isExists = true;
      break;
    }
  }

  return isExists;
}

void ServerConfig::addClient(const QString &clientName)
{
  int serverIndex = -1;
  const auto screenName = Settings::value(Settings::Core::ComputerName).toString();

  if (findScreenName(screenName, serverIndex)) {
    m_screens[serverIndex].markAsPrimary();
  } else {
    fixNoServer(screenName, serverIndex);
  }

  m_screens.addScreenByPriority(Screen(clientName));
}

void ServerConfig::setConfigFile(const QString &configFile) const
{
  Settings::setValue(Settings::Server::ExternalConfigFile, configFile);
}

void ServerConfig::setUseExternalConfig(bool useExternalConfig) const
{
  Settings::setValue(Settings::Server::ExternalConfig, useExternalConfig);
}

bool ServerConfig::findScreenName(const QString &name, int &index)
{
  bool found = false;
  for (int i = 0; i < screens().size(); i++) {
    if (!screens()[i].isNull() && screens()[i].name().compare(name) == 0) {
      index = i;
      found = true;
      break;
    }
  }
  return found;
}

bool ServerConfig::fixNoServer(const QString &name, int &index)
{
  bool fixed = false;
  if (screens()[serverDefaultIndex].isNull()) {
    m_screens[serverDefaultIndex].setName(name);
    m_screens[serverDefaultIndex].markAsPrimary();
    index = serverDefaultIndex;
    fixed = true;
  }

  return fixed;
}

size_t ServerConfig::defaultClipboardSharingSize()
{
  return 3 * 1024; // 3 MiB
}

size_t ServerConfig::setClipboardSharingSize(size_t size)
{
  if (size) {
    size += 512; // Round up to the nearest megabyte
    size /= 1024;
    size *= 1024;
    setClipboardSharing(true);
  } else {
    setClipboardSharing(false);
  }
  using std::swap;
  swap(size, m_clipboardSharingSize);
  return size;
}

QSettingsProxy &ServerConfig::settings()
{
  return Settings::proxy();
}

} // namespace synergy::gui
