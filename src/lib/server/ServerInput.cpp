/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Deskflow Developers.
 * SPDX-FileCopyrightText: (C) 2012 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "server/Server.h"

#include "AppUtil.h"
#include "IPlatformScreen.h"
#include "OptionTypes.h"
#include "PacketStreamFilter.h"
#include "ProtocolTypes.h"
#include "Screen.h"
#include "StreamChunker.h"
#include "SynergyException.h"
#include "app/protocol/FileChunk.h"
#include "app/protocol/FileTransferOutbound.h"
#include "base/IEventQueue.h"
#include "base/Log.h"
#include "ipc/CoreIpc.h"
#include "net/TCPSocket.h"
#include "server/ClientListener.h"
#include "server/ClientProxy.h"
#include "server/ClientProxyUnknown.h"
#include "server/PrimaryClient.h"

#include <QString>
#include <QStringList>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <limits>
#include <utility>

using namespace synergy::server;

namespace {

int32_t scaleMouseDelta(int32_t delta, double scale)
{
  // DMRM 用有符号的 16 位字段保存每个轴的数值。
  constexpr int32_t minimum = std::numeric_limits<int16_t>::min();
  constexpr int32_t maximum = std::numeric_limits<int16_t>::max();
  if (scale == 1.0)
    return std::clamp(delta, minimum, maximum);
  return static_cast<int32_t>(
      std::clamp(std::round(delta * scale), static_cast<double>(minimum), static_cast<double>(maximum))
  );
}

} // namespace

//
// Server
//

void Server::handleKeyDownEvent(const Event &event)
{
  const auto *info = static_cast<IPlatformScreen::KeyInfo *>(event.getData());
  auto lang = getCurrentLanguageCached();
  onKeyDown(info->m_key, info->m_mask, info->m_button, lang, info->m_screens.c_str());
}

void Server::handleKeyUpEvent(const Event &event)
{
  auto *info = static_cast<IPlatformScreen::KeyInfo *>(event.getData());
  onKeyUp(info->m_key, info->m_mask, info->m_button, info->m_screens.c_str());
}

void Server::handleKeyRepeatEvent(const Event &event)
{
  const auto *info = static_cast<IPlatformScreen::KeyInfo *>(event.getData());
  auto lang = getCurrentLanguageCached();
  onKeyRepeat(info->m_key, info->m_mask, info->m_count, info->m_button, lang);
}

const std::string &Server::getCurrentLanguageCached()
{
  // 有些平台查询布局很耗时（X11 每次都会打开显示连接），
  // 所以短时间内复用上次的结果
  constexpr double kCacheSeconds = 2.0;
  const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  if (m_languageCodeCache.empty() || now - m_languageCodeCachedAt > kCacheSeconds) {
    m_languageCodeCache = AppUtil::instance().getCurrentLanguageCode();
    m_languageCodeCachedAt = now;
  }
  return m_languageCodeCache;
}

void Server::handleButtonDownEvent(const Event &event)
{
  const auto *info = static_cast<IPlatformScreen::ButtonInfo *>(event.getData());
  onMouseDown(info->m_button);
}

void Server::handleButtonUpEvent(const Event &event)
{
  const auto *info = static_cast<IPlatformScreen::ButtonInfo *>(event.getData());
  onMouseUp(info->m_button);
}

void Server::handleMotionPrimaryEvent(const Event &event)
{
  const auto *info = static_cast<IPlatformScreen::MotionInfo *>(event.getData());
  onMouseMovePrimary(info->m_x, info->m_y);
}

void Server::handleMotionSecondaryEvent(const Event &event)
{
  const auto *info = static_cast<IPlatformScreen::MotionInfo *>(event.getData());
  onMouseMoveSecondary(info->m_x, info->m_y);
}

void Server::handleWheelEvent(const Event &event)
{
  const auto *info = static_cast<IPlatformScreen::WheelInfo *>(event.getData());
  onMouseWheel(info->m_xDelta, info->m_yDelta);
}

void Server::handleSwitchToScreenEvent(const Event &event)
{
  const auto *info = static_cast<SwitchToScreenInfo *>(event.getData());

  ClientList::const_iterator index = m_clients.find(info->m_screen);
  if (index == m_clients.end()) {
    LOG_VERBOSE("screen \"%s\" not active", info->m_screen.c_str());
  } else {
    jumpToScreen(index->second);
  }
}

void Server::handleSwitchInDirectionEvent(const Event &event)
{
  const auto *info = static_cast<SwitchInDirectionInfo *>(event.getData());

  // 从当前屏幕中心跳到所选方向的屏幕
  int32_t x = m_x;
  int32_t y = m_y;
  BaseClientProxy *newScreen = getNeighbor(m_active, info->m_direction, x, y);
  if (newScreen == nullptr) {
    LOG_VERBOSE("no neighbor %s", Config::dirName(info->m_direction));
  } else {
    jumpToScreen(newScreen);
  }
}

void Server::handleToggleScreenEvent(const Event &)
{
  // 按配置顺序获取已连接的屏幕列表
  std::vector<std::string> screens;
  getClients(screens);

  if (screens.size() < 2) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "not enough screens to toggle"));
    return;
  }

  // 找到当前活动屏幕
  std::string currentScreen = getName(m_active);
  auto it = std::ranges::find(screens, currentScreen);
  if (it == screens.end()) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "current screen not found in list"));
    return;
  }

  // 找到下一个屏幕
  auto nextIt = it + 1;
  if (nextIt == screens.end()) {
    nextIt = screens.begin();
  }

  // 找到下一个屏幕对应的客户端
  ClientList::const_iterator clientIt = m_clients.find(*nextIt);
  if (clientIt == m_clients.end()) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "next screen not active"));
    return;
  }

  jumpToScreen(clientIt->second);
}

void Server::handleKeyboardBroadcastEvent(const Event &event)
{
  const auto *info = static_cast<KeyboardBroadcastInfo *>(event.getData());

  // 选择新状态
  bool newState;
  switch (info->m_state) {
  default:
  case KeyboardBroadcastInfo::kOn:
    newState = true;
    break;

  case KeyboardBroadcastInfo::kOff:
    newState = false;
    break;

  case KeyboardBroadcastInfo::kToggle:
    newState = !m_keyboardBroadcasting;
    break;
  }

  // 进入新状态
  if (newState != m_keyboardBroadcasting || info->m_screens != m_keyboardBroadcastingScreens) {
    m_keyboardBroadcasting = newState;
    m_keyboardBroadcastingScreens = info->m_screens;
    LOG(
        (CLOG_DEBUG "keyboard broadcasting %s: %s", m_keyboardBroadcasting ? "on" : "off",
         m_keyboardBroadcastingScreens.c_str())
    );
  }
}

void Server::handleLockCursorToScreenEvent(const Event &event)
{
  const auto *info = static_cast<LockCursorToScreenInfo *>(event.getData());

  // 选择新状态
  bool newState;
  switch (info->m_state) {
  default:
  case LockCursorToScreenInfo::kOn:
    newState = true;
    break;

  case LockCursorToScreenInfo::kOff:
    newState = false;
    break;

  case LockCursorToScreenInfo::kToggle:
    newState = !m_lockedToScreen;
    break;
  }

  // 进入新状态
  if (newState != m_lockedToScreen) {
    m_lockedToScreen = newState;
    LOG_INFO("cursor %s current screen", m_lockedToScreen ? "locked to" : "unlocked from");

    m_primaryClient->reconfigure(getActivePrimarySides());
    if (!isLockedToScreenServer()) {
      stopRelativeMoves();
    }
  }
}

void Server::onKeyDown(KeyID id, KeyModifierMask mask, KeyButton button, const std::string &lang, const char *screens)
{
  LOG_VERBOSE("onKeyDown id=%d mask=0x%04x button=0x%04x lang=%s", id, mask, button, lang.c_str());
  assert(m_active != nullptr);

  // 转发
  const bool defaultTargets = IKeyState::KeyInfo::isDefault(screens);
  if (!m_keyboardBroadcasting && defaultTargets) {
    m_active->keyDown(id, mask, button, lang);
  } else {
    if (defaultTargets) {
      screens = m_keyboardBroadcastingScreens.c_str();
      if (IKeyState::KeyInfo::isDefault(screens)) {
        screens = "*";
      }
    }
    for (ClientList::const_iterator index = m_clients.begin(); index != m_clients.end(); ++index) {
      if (IKeyState::KeyInfo::contains(screens, index->first)) {
        index->second->keyDown(id, mask, button, lang);
      }
    }
  }
}

void Server::onKeyUp(KeyID id, KeyModifierMask mask, KeyButton button, const char *screens)
{
  LOG_VERBOSE("onKeyUp id=%d mask=0x%04x button=0x%04x", id, mask, button);
  assert(m_active != nullptr);

  // 转发
  const bool defaultTargets = IKeyState::KeyInfo::isDefault(screens);
  if (!m_keyboardBroadcasting && defaultTargets) {
    m_active->keyUp(id, mask, button);
  } else {
    if (defaultTargets) {
      screens = m_keyboardBroadcastingScreens.c_str();
      if (IKeyState::KeyInfo::isDefault(screens)) {
        screens = "*";
      }
    }
    for (ClientList::const_iterator index = m_clients.begin(); index != m_clients.end(); ++index) {
      if (IKeyState::KeyInfo::contains(screens, index->first)) {
        index->second->keyUp(id, mask, button);
      }
    }
  }
}

void Server::onKeyRepeat(KeyID id, KeyModifierMask mask, int32_t count, KeyButton button, const std::string &lang)
{
  LOG(
      (CLOG_VERBOSE "onKeyRepeat id=%d mask=0x%04x count=%d button=0x%04x lang=\"%s\"", id, mask, count, button,
       lang.c_str())
  );
  assert(m_active != nullptr);

  // 转发
  m_active->keyRepeat(id, mask, count, button, lang);
}

void Server::onMouseDown(ButtonID id)
{
  LOG_VERBOSE("onMouseDown id=%d", id);
  assert(m_active != nullptr);

  // 转发
  m_active->mouseDown(id);
}

void Server::onMouseUp(ButtonID id)
{
  LOG_VERBOSE("onMouseUp id=%d", id);
  assert(m_active != nullptr);

  // 转发
  m_active->mouseUp(id);
}

bool Server::onMouseMovePrimary(int32_t x, int32_t y)
{
  LOG_VERBOSE("onMouseMovePrimary %d,%d", x, y);

  // 鼠标在主屏（服务端屏幕）上移动
  if (m_active != m_primaryClient) {
    // 过期事件：实际上已经在副屏上
    return false;
  }

  // 保存上次的移动量
  m_xDelta2 = m_xDelta;
  m_yDelta2 = m_yDelta;

  // 保存当前移动量
  m_xDelta = x - m_x;
  m_yDelta = y - m_y;

  // 保存位置
  m_x = x;
  m_y = y;

  // 获取屏幕尺寸和位置
  int32_t ax;
  int32_t ay;
  int32_t aw;
  int32_t ah;
  m_active->getShape(ax, ay, aw, ah);
  int32_t zoneSize = getJumpZoneSize(m_active);

  // 把位置限制在屏幕范围内
  int32_t xc = x;
  int32_t yc = y;
  if (xc < ax + zoneSize) {
    xc = ax;
  } else if (xc >= ax + aw - zoneSize) {
    xc = ax + aw - 1;
  }
  if (yc < ay + zoneSize) {
    yc = ay;
  } else if (yc >= ay + ah - zoneSize) {
    yc = ay + ah - 1;
  }

  // 检查是否应该切换屏幕。
  // 光标在角落时，水平和垂直方向都可能有屏幕，
  // 所以两个方向都要检查。
  using enum Direction;
  auto dirh = NoDirection;
  auto dirv = NoDirection;
  int32_t xh = x;
  int32_t yv = y;
  if (x < ax + zoneSize) {
    xh -= zoneSize;
    dirh = Left;
  } else if (x >= ax + aw - zoneSize) {
    xh += zoneSize;
    dirh = Right;
  }
  if (y < ay + zoneSize) {
    yv -= zoneSize;
    dirv = Top;
  } else if (y >= ay + ah - zoneSize) {
    yv += zoneSize;
    dirv = Bottom;
  }
  if (dirh == NoDirection && dirv == NoDirection) {
    // 仍在本地屏幕上
    noSwitch(x, y);
    return false;
  }

  // 同时检查水平和垂直方向
  std::array<Direction, 2> dirs = {dirh, dirv};
  std::array<int32_t, 2> xs = {xh, x};
  std::array<int32_t, 2> ys = {y, yv};
  for (int i = 0; i < 2; ++i) {
    Direction dir = dirs.at(i);
    if (dir == NoDirection) {
      continue;
    }
    x = xs.at(i);
    y = ys.at(i);
    // 获取跳转目标
    BaseClientProxy *newScreen = mapToNeighbor(m_active, dir, x, y);

    // 是否应该切换？
    if (isSwitchOkay(newScreen, dir, x, y, xc, yc)) {
      // 切换屏幕
      switchScreen(newScreen, x, y, false);
      return true;
    }
  }

  return false;
}

double Server::readMouseMotionScale()
{
  const char *setting = std::getenv("SYNERGY_MOUSE_ADJUSTMENT");
  if (!setting)
    return 1.0;
  try {
    size_t end = 0;
    const double scale = std::stod(setting, &end);
    while (std::isspace(static_cast<unsigned char>(setting[end])))
      ++end;
    if (setting[end] == '\0' && std::isfinite(scale))
      return scale;
  } catch (const std::exception &) {
    // 文本无效或数字超出 double 范围时使用默认值。
  }
  LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "Invalid mouse movement multiplier. Using the original speed."));
  return 1.0;
}

void Server::onMouseMoveSecondary(int32_t dx, int32_t dy)
{
  LOG_VERBOSE("mouse move on secondary: %+d,%+d", dx, dy);
  // 鼠标在副屏（客户端屏幕）上移动
  assert(m_active != nullptr);
  if (m_active == m_primaryClient) {
    // 过期事件：实际上已经在主屏上
    return;
  }
  dx = scaleMouseDelta(dx, m_mouseMotionScale);
  dy = scaleMouseDelta(dy, m_mouseMotionScale);
  if (m_mouseMotionScale != 1.0)
    LOG_VERBOSE("adjusted mouse x %.2f: %+d,%+d", m_mouseMotionScale, dx, dy);

  // 如果在副屏使用相对移动，且光标已锁定到屏幕
  // （锁定会启用相对移动），就发送鼠标的相对移动量。
  // 此时假装鼠标没有实际移动，因为副屏上的程序可能会
  // 改变鼠标位置，我们无法知道它的真实位置。
  if (m_relativeMoves && isLockedToScreenServer()) {
    LOG_VERBOSE("relative move on %s by %d,%d", getName(m_active).c_str(), dx, dy);
    m_active->mouseRelativeMove(dx, dy);
    return;
  }

  // 保存原位置
  const int32_t xOld = m_x;
  const int32_t yOld = m_y;

  // 保存上次的移动量
  m_xDelta2 = m_xDelta;
  m_yDelta2 = m_yDelta;

  // 保存当前移动量
  m_xDelta = dx;
  m_yDelta = dy;

  // 累加移动量
  m_x += dx;
  m_y += dy;

  // 获取屏幕尺寸和位置
  int32_t ax;
  int32_t ay;
  int32_t aw;
  int32_t ah;
  m_active->getShape(ax, ay, aw, ah);

  // 找到相邻屏幕的方向并获取相邻屏幕
  bool jump = true;
  BaseClientProxy *newScreen;
  do {
    // 把位置限制在屏幕范围内
    int32_t xc = m_x;
    int32_t yc = m_y;
    if (xc < ax) {
      xc = ax;
    } else if (xc >= ax + aw) {
      xc = ax + aw - 1;
    }
    if (yc < ay) {
      yc = ay;
    } else if (yc >= ay + ah) {
      yc = ay + ah - 1;
    }

    Direction dir;
    using enum Direction;
    if (m_x < ax) {
      dir = Left;
    } else if (m_x > ax + aw - 1) {
      dir = Right;
    } else if (m_y < ay) {
      dir = Top;
    } else if (m_y > ay + ah - 1) {
      dir = Bottom;
    } else {
      // 还没有离开屏幕
      newScreen = m_active;
      jump = false;

      // 如果正在等待，且鼠标已离开等待的边缘，就停止等待。
      // 鼠标不在边缘时，也要准备好检测双击边缘。
      if (m_switchScreen != nullptr) {
        bool clearWait;
        int32_t zoneSize = m_primaryClient->getJumpZoneSize();
        switch (m_switchDir) {
        case Left:
          clearWait = (m_x >= ax + zoneSize);
          break;

        case Right:
          clearWait = (m_x <= ax + aw - 1 - zoneSize);
          break;

        case Top:
          clearWait = (m_y >= ay + zoneSize);
          break;

        case Bottom:
          clearWait = (m_y <= ay + ah - 1 + zoneSize);
          break;

        default:
          clearWait = false;
          break;
        }
        if (clearWait) {
          // 仍在本地屏幕上
          noSwitch(m_x, m_y);
        }
      }

      // 跳过此代码块的剩余部分
      break;
    }

    // 尝试切换屏幕，先获取相邻屏幕。
    newScreen = mapToNeighbor(m_active, dir, m_x, m_y);

    // 检查是否应该切换
    if (!isSwitchOkay(newScreen, dir, m_x, m_y, xc, yc)) {
      newScreen = m_active;
      jump = false;
    }
  } while (false);

  if (jump) {
    int32_t newX = m_x;
    int32_t newY = m_y;

    // 切换屏幕
    switchScreen(newScreen, newX, newY, false);
  } else {
    // 仍在同一屏幕，把鼠标限制在屏幕边缘。
    m_x = xOld + dx;
    m_y = yOld + dy;
    // 每次移动事件都会执行这些诊断；只有实际启用详细日志时
    // 才生成客户端名称
    const bool verboseLogs = CLOG->getFilter() >= LogLevel::Level::Verbose;
    if (m_x < ax) {
      m_x = ax;
      if (verboseLogs) {
        LOG_VERBOSE("clamp to left of \"%s\"", getName(m_active).c_str());
      }
    } else if (m_x > ax + aw - 1) {
      m_x = ax + aw - 1;
      if (verboseLogs) {
        LOG_VERBOSE("clamp to right of \"%s\"", getName(m_active).c_str());
      }
    }
    if (m_y < ay) {
      m_y = ay;
      if (verboseLogs) {
        LOG_VERBOSE("clamp to top of \"%s\"", getName(m_active).c_str());
      }
    } else if (m_y > ay + ah - 1) {
      m_y = ay + ah - 1;
      if (verboseLogs) {
        LOG_VERBOSE("clamp to bottom of \"%s\"", getName(m_active).c_str());
      }
    }

    // 如果光标位置有变化，就移动光标。
    if (m_x != xOld || m_y != yOld) {
      if (verboseLogs) {
        LOG_VERBOSE("move on %s to %d,%d", getName(m_active).c_str(), m_x, m_y);
      }
      m_active->mouseMove(m_x, m_y);
    }
  }
}

void Server::onMouseWheel(int32_t xDelta, int32_t yDelta)
{
  LOG_VERBOSE("onMouseWheel %+d,%+d", xDelta, yDelta);
  assert(m_active != nullptr);

  // 转发
  m_active->mouseWheel(xDelta, yDelta);
}
