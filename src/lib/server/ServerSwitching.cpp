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

#ifdef _WIN32
#include <algorithm>
#include <array>
#endif
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <optional>
#include <utility>

using namespace synergy::server;

//
// Server
//

bool Server::isLockedToScreenServer() const
{
  // 滚动锁定键（scroll lock）开着就算锁定
  return m_lockedToScreen;
}

bool Server::isLockedToScreen() const
{
  if (m_disableLockToScreen) {
    return false;
  }

  // 我们自己说锁着就算锁定
  if (isLockedToScreenServer()) {
    if (!m_defaultLockToScreenState) {
      LOG_INFO(QT_TRANSLATE_NOOP("EngineLogMessages", "cursor is locked to screen, check scroll lock key"));
    }
    return true;
  }

  // 主屏说锁着就算锁定
  if (m_primaryClient->isLockedToScreen()) {
    return true;
  }

  // 没锁
  return false;
}

int32_t Server::getJumpZoneSize(const BaseClientProxy *client) const
{
  if (client == m_primaryClient) {
    return m_primaryClient->getJumpZoneSize();
  } else {
    return 0;
  }
}

void Server::switchScreen(BaseClientProxy *dst, int32_t x, int32_t y, bool forScreensaver)
{
  assert(dst != nullptr);

  int32_t dx;
  int32_t dy;
  int32_t dw;
  int32_t dh;
  dst->getShape(dx, dy, dw, dh);

  // 在 wayland 上弹出门户权限对话框时，这些条件似乎都会触发。以前是
  // assert，但那很烦：服务端鼠标直接没法用，还得 ssh 进来杀进程。
  // 打条警告就够了。
  if (x < dx) {
    LOG_WARN(
        "on switch, x (%d) is less than the left boundary dx (%d)", //
        x, dx
    );
  }
  if (y < dy) {
    LOG_WARN(
        "on switch, y (%d) is less than the top boundary dy (%d)", //
        y, dy
    );
  }
  if (x >= dx + dw) {
    LOG_WARN(
        "on switch, x (%d) exceeds the right boundary (dx + width = %d)", //
        x, dx + dw
    );
  }
  if (y >= dy + dh) {
    LOG_WARN(
        "on switch, y (%d) exceeds the bottom boundary (dy + height = %d)", //
        y, dy + dh
    );
  }

  assert(m_active != nullptr);

  LOG_INFO("switch from \"%s\" to \"%s\" at %d,%d", getName(m_active).c_str(), getName(dst).c_str(), x, y);

  // 不再等待切换
  stopSwitch();

  // 记录新位置
  m_x = x;
  m_y = y;
  m_xDelta = 0;
  m_yDelta = 0;
  m_xDelta2 = 0;
  m_yDelta2 = 0;

  // 绕一圈等于离开当前屏幕再进一次。纯属浪费时间，
  // 所以跳过，直接把鼠标挪过去。
  if (m_active != dst) {
    // leave() 会把光标从拖放目标窗口挪走（Windows），走之前先把进行中的
    // 文件拖放捕获住。其它平台返回空。
    std::vector<std::string> outboundFiles;
    if (m_active == m_primaryClient) {
      outboundFiles = m_screen->takeDraggingPaths();
    }

    // 离开当前屏幕
    if (!m_active->leave()) {
      // 离不开
      LOG_WARN(QT_TRANSLATE_NOOP("EngineLogMessages", "can't leave screen"));
      return;
    }

    if (!outboundFiles.empty()) {
      const auto bytes = sendLocalFiles(outboundFiles);
      LOG_INFO(
          "sent drag-and-drop transfer: %zu path(s), %llu byte(s)", outboundFiles.size(),
          static_cast<unsigned long long>(bytes)
      );
    }

    // 离开的是主屏的话，把主屏客户端的剪贴板刷新一遍。
    if (m_active == m_primaryClient && clipboardSharingEnabled()) {
      for (ClipboardID id = 0; id < kClipboardEnd; ++id) {
        const ClipboardInfo &clipboard = m_clipboards[id];
        if (clipboard.m_clipboardOwner == getName(m_primaryClient)) {
          onClipboardChanged(m_primaryClient, id, clipboard.m_clipboardSeqNum);
        }
      }
    }

#if defined(__APPLE__)
    if (dst != m_primaryClient) {
      std::string secureInputApplication = m_primaryClient->getSecureInputApp();
      if (secureInputApplication != "") {
        // 在服务端显示通知
        m_primaryClient->secureInputNotification(secureInputApplication);
        // 在客户端显示通知
        dst->secureInputNotification(secureInputApplication);
      }
    }
#endif

    // 切过去
    m_active = dst;

    // 进入序号加一
    ++m_seqNum;

    // 进入新屏幕
    m_active->enter(x, y, m_seqNum, m_primaryClient->getToggleMask(), forScreensaver);

    if (clipboardSharingEnabled()) {
      // 把剪贴板数据发给新的活动屏幕
      for (ClipboardID id = 0; id < kClipboardEnd; ++id) {
        // 没办法的权宜之计
        if (m_clipboards[id].m_clipboard.marshall().size() > (m_maximumClipboardSize * 1024)) {
          continue;
        }
        m_active->setClipboard(id, &m_clipboards[id].m_clipboard);
      }
    }

    auto *info = new Server::SwitchToScreenInfo(m_active->getName());
    m_events->addEvent(Event(EventTypes::ServerScreenSwitched, this, info));
  } else {
    m_active->mouseMove(x, y);
  }
}

void Server::jumpToScreen(BaseClientProxy *newScreen)
{
  assert(newScreen != nullptr);

  // 记下活动屏幕上当前的光标位置
  m_active->setJumpCursorPos(m_x, m_y);

  // 取目标屏幕上的上一次光标位置
  int32_t x;
  int32_t y;
  newScreen->getJumpCursorPos(x, y);

  switchScreen(newScreen, x, y, false);
}

float Server::mapToFraction(const BaseClientProxy *client, Direction dir, int32_t x, int32_t y) const
{
  int32_t sx;
  int32_t sy;
  int32_t sw;
  int32_t sh;
  client->getShape(sx, sy, sw, sh);
  switch (dir) {
    using enum Direction;
  case Left:
  case Right:
    return (y - sy + 0.5f) / static_cast<float>(sh);

  case Top:
  case Bottom:
    return (x - sx + 0.5f) / static_cast<float>(sw);

  case NoDirection:
    throw InvalidProtocolException();
  }
  return 0.0f;
}

void Server::mapToPixel(const BaseClientProxy *client, Direction dir, float f, int32_t &x, int32_t &y) const
{
  int32_t sx;
  int32_t sy;
  int32_t sw;
  int32_t sh;
  client->getShape(sx, sy, sw, sh);
  switch (dir) {
    using enum Direction;
  case Left:
  case Right:
    y = static_cast<int32_t>(f * sh) + sy;
    break;

  case Top:
  case Bottom:
    x = static_cast<int32_t>(f * sw) + sx;
    break;

  case NoDirection:
    throw InvalidProtocolException();
  }
}

bool Server::hasAnyNeighbor(const BaseClientProxy *client, Direction dir) const
{
  assert(client != nullptr);

  return m_config->hasNeighbor(getName(client), dir);
}

BaseClientProxy *Server::getNeighbor(const BaseClientProxy *src, Direction dir, int32_t &x, int32_t &y) const
{
  // 注意 -- 进入前必须已持有锁

  assert(src != nullptr);

  // 取源屏幕名
  std::string srcName = getName(src);
  assert(!srcName.empty());
  LOG_VERBOSE("find neighbor on %s of \"%s\"", Config::dirName(dir), srcName.c_str());

  // 把位置换算成比例
  float t = mapToFraction(src, dir, x, y);

  // 路线可能在同一条边的另一段重新经过某个屏幕。两个坐标都要比，
  // 并定期推进检查点（Brent 环检测）。常数存储，不多查邻居。
  std::string checkpointName;
  float checkpointPosition = 0.0f;
  std::size_t checkpointInterval = 1;
  std::size_t remaining = 1;

  // 沿 dir 方向找最近的邻居
  float tTmp;
  for (;;) {
    std::string dstName(m_config->getNeighbor(srcName, dir, t, &tTmp));

    // 这个方向上没有更远的连接了。
    if (dstName.empty()) {
      LOG_VERBOSE("no neighbor on %s of \"%s\"", Config::dirName(dir), srcName.c_str());
      return nullptr;
    }

    // 查邻居。屏幕已连接且就绪的话就可以停了。
    if (ClientList::const_iterator index = m_clients.find(dstName); index != m_clients.end()) {
      LOG_VERBOSE("\"%s\" is on %s of \"%s\" at %f", dstName.c_str(), Config::dirName(dir), srcName.c_str(), t);
      mapToPixel(index->second, dir, tTmp, x, y);
      return index->second;
    }

    if (dstName == checkpointName && tTmp == checkpointPosition) {
      LOG_VERBOSE(QT_TRANSLATE_NOOP("EngineLogMessages", "Screen layout route loops through offline screens."));
      return nullptr;
    }
    if (--remaining == 0) {
      checkpointName = dstName;
      checkpointPosition = tTmp;
      checkpointInterval *= 2;
      remaining = checkpointInterval;
    }

    // 跳过未连接的屏幕
    LOG_VERBOSE("ignored \"%s\" on %s of \"%s\"", dstName.c_str(), Config::dirName(dir), srcName.c_str());
    srcName = std::move(dstName);

    // 用被跳过屏幕上的位置
    t = tTmp;
  }
}

BaseClientProxy *Server::mapToNeighbor(BaseClientProxy *src, Direction srcSide, int32_t &x, int32_t &y) const
{
  // 注意 -- 进入前必须已持有锁

  assert(src != nullptr);

  // 取第一个邻居
  BaseClientProxy *dst = getNeighbor(src, srcSide, x, y);
  if (dst == nullptr) {
    return nullptr;
  }

  // 取源屏幕尺寸
  int32_t dx;
  int32_t dy;
  int32_t dw;
  int32_t dh;
  BaseClientProxy *lastGoodScreen = src;
  lastGoodScreen->getShape(dx, dy, dw, dh);

  // 找目标屏幕，只调 x 或 y 其中一个。搜索在一种「规范屏幕空间」里做：
  // 每块屏幕的左上角都是 0,0。进搜索前把实际坐标转成规范坐标，
  // 出来时再转回去。
  switch (srcSide) {
    using enum Direction;
  case Left:
    x -= dx;
    while (dst != nullptr) {
      lastGoodScreen = dst;
      lastGoodScreen->getShape(dx, dy, dw, dh);
      x += dw;
      if (x >= 0) {
        break;
      }
      LOG_VERBOSE("skipping over screen %s", getName(dst).c_str());
      dst = getNeighbor(lastGoodScreen, srcSide, x, y);
    }
    assert(lastGoodScreen != nullptr);
    x += dx;
    break;

  case Right:
    x -= dx;
    while (dst != nullptr) {
      x -= dw;
      lastGoodScreen = dst;
      lastGoodScreen->getShape(dx, dy, dw, dh);
      if (x < dw) {
        break;
      }
      LOG_VERBOSE("skipping over screen %s", getName(dst).c_str());
      dst = getNeighbor(lastGoodScreen, srcSide, x, y);
    }
    assert(lastGoodScreen != nullptr);
    x += dx;
    break;

  case Top:
    y -= dy;
    while (dst != nullptr) {
      lastGoodScreen = dst;
      lastGoodScreen->getShape(dx, dy, dw, dh);
      y += dh;
      if (y >= 0) {
        break;
      }
      LOG_VERBOSE("skipping over screen %s", getName(dst).c_str());
      dst = getNeighbor(lastGoodScreen, srcSide, x, y);
    }
    assert(lastGoodScreen != nullptr);
    y += dy;
    break;

  case Bottom:
    y -= dy;
    while (dst != nullptr) {
      y -= dh;
      lastGoodScreen = dst;
      lastGoodScreen->getShape(dx, dy, dw, dh);
      if (y < dh) {
        break;
      }
      LOG_VERBOSE("skipping over screen %s", getName(dst).c_str());
      dst = getNeighbor(lastGoodScreen, srcSide, x, y);
    }
    assert(lastGoodScreen != nullptr);
    y += dy;
    break;

  case NoDirection:
    throw InvalidProtocolException();
  }

  // 存下目标屏幕
  assert(lastGoodScreen != nullptr);
  dst = lastGoodScreen;

  // 进主屏的话，要往里走得足够深，避开跳转区。
  // 进的那条边没有邻居（不对称边）就不用往里挪，
  // 那条边触发不了跳转。
  avoidJumpZone(dst, srcSide, x, y);

  return dst;
}

void Server::avoidJumpZone(const BaseClientProxy *dst, Direction dir, int32_t &x, int32_t &y) const
{
  // 只有主屏才需要避开跳转区
  if (dst != m_primaryClient) {
    return;
  }

  const std::string dstName(getName(dst));
  int32_t dx;
  int32_t dy;
  int32_t dw;
  int32_t dh;
  dst->getShape(dx, dy, dw, dh);
  float t = mapToFraction(dst, dir, x, y);
  int32_t z = getJumpZoneSize(dst);

  // 往里走得足够深，避开跳转区。进的那条边没有邻居（不对称边）
  // 就不用往里挪，那条边触发不了跳转。
  switch (dir) {
    using enum Direction;
  case Left:
    if (!m_config->getNeighbor(dstName, Right, t, nullptr).empty() && x > dx + dw - 1 - z)
      x = dx + dw - 1 - z;
    break;

  case Right:
    if (!m_config->getNeighbor(dstName, Left, t, nullptr).empty() && x < dx + z)
      x = dx + z;
    break;

  case Top:
    if (!m_config->getNeighbor(dstName, Bottom, t, nullptr).empty() && y > dy + dh - 1 - z)
      y = dy + dh - 1 - z;
    break;

  case Bottom:
    if (!m_config->getNeighbor(dstName, Top, t, nullptr).empty() && y < dy + z)
      y = dy + z;
    break;

  case NoDirection:
    throw InvalidProtocolException();
  }
}

bool Server::isSwitchOkay(
    BaseClientProxy *newScreen, Direction dir, int32_t x, int32_t y, int32_t xActive, int32_t yActive
)
{
  LOG_VERBOSE("try to leave \"%s\" on %s", getName(m_active).c_str(), Config::dirName(dir));

  // 有邻居吗？
  if (newScreen == nullptr) {
    // 没邻居。不切，之后也不试了。
    LOG_VERBOSE("no neighbor %s", Config::dirName(dir));
    stopSwitch();
    return false;
  }

  if (isLockedToScreen()) {
    LOG_VERBOSE("locked to screen");
    stopSwitch();
    return false;
  }
  if (!hasRequiredSwitchModifiers()) {
    LOG_VERBOSE("need modifiers to switch");
    stopSwitch();
    return false;
  }

  // 到底切不切？
  bool preventSwitch = false;
  bool allowSwitch = false;

  // 记下切换方向有没有变。变了就存下新方向和新屏幕。
  bool isNewDirection = (dir != m_switchDir);
  if (isNewDirection || m_switchScreen == nullptr) {
    m_switchDir = dir;
    m_switchScreen = newScreen;
  }

  // 是不是双击（double tap）？在不在乎？
  if (!allowSwitch && m_switchTwoTapDelay > 0.0) {
    if (isNewDirection || !isSwitchTwoTapStarted() || !shouldSwitchTwoTap()) {
      // 敲的是另一条边或新边，或者第二次敲得不够快。
      // 准备等第二下。
      preventSwitch = true;
      startSwitchTwoTap();
    } else {
      // 收到第二下
      allowSwitch = true;
    }
  }

  // 切换前要等的话，准备好稍后再切
  if (!allowSwitch && m_switchWaitDelay > 0.0) {
    if (isNewDirection || !isSwitchWaitStarted()) {
      startSwitchWait(x, y);
    }
    preventSwitch = true;
  }

  // 是不是在锁定角里？先看屏幕自己有没有设这个选项，
  // 没有再看全局选项。
  const Config::ScreenOptions *options = m_config->getOptions(getName(m_active));
  if (options == nullptr || !options->contains(kOptionScreenSwitchCorners)) {
    options = m_config->getOptions("");
  }
  if (options != nullptr && options->contains(kOptionScreenSwitchCorners)) {
    // 取角落掩码和大小
    Config::ScreenOptions::const_iterator i = options->find(kOptionScreenSwitchCorners);
    auto corners = static_cast<uint32_t>(i->second);
    i = options->find(kOptionScreenSwitchCornerSize);
    int32_t size = 0;
    if (i != options->end()) {
      size = i->second;
    }

    // 看是不是在锁定角里
    if ((getCorner(m_active, xActive, yActive, size) & corners) != 0) {
      // 是的，不让切
      LOG_VERBOSE("locked in corner");
      preventSwitch = true;
      stopSwitch();
    }
  }

  return !preventSwitch;
}

bool Server::hasRequiredSwitchModifiers() const
{
  const auto required = (m_switchNeedsShift ? KeyModifierShift : 0) | (m_switchNeedsControl ? KeyModifierControl : 0) |
                        (m_switchNeedsAlt ? KeyModifierAlt : 0);
  return required == 0 || (m_primaryClient->getToggleMask() & required) == required;
}

void Server::noSwitch(int32_t x, int32_t y)
{
  armSwitchTwoTap(x, y);
  stopSwitchWait();
}

void Server::stopSwitch()
{
  if (m_switchScreen != nullptr) {
    m_switchScreen = nullptr;
    m_switchDir = Direction::NoDirection;
    stopSwitchTwoTap();
    stopSwitchWait();
  }
}

void Server::startSwitchTwoTap()
{
  m_switchTwoTapEngaged = true;
  m_switchTwoTapArmed = false;
  m_switchTwoTapTimer.reset();
  LOG_VERBOSE("waiting for second tap");
}

void Server::armSwitchTwoTap(int32_t x, int32_t y)
{
  if (m_switchTwoTapEngaged) {
    if (m_switchTwoTapTimer.getTime() > m_switchTwoTapDelay) {
      // 第二下隔太久。解除武装。
      stopSwitchTwoTap();
    } else if (!m_switchTwoTapArmed) {
      // 还来得及双击。看有没有离开过敲击区，
      // 离开过就把双击武装起来。
      int32_t ax;
      int32_t ay;
      int32_t aw;
      int32_t ah;
      m_active->getShape(ax, ay, aw, ah);
      int32_t tapZone = m_primaryClient->getJumpZoneSize();
      if (tapZone < m_switchTwoTapZone) {
        tapZone = m_switchTwoTapZone;
      }
      if (x >= ax + tapZone && x < ax + aw - tapZone && y >= ay + tapZone && y < ay + ah - tapZone) {
        // win32 会造假鼠标事件，方向看起来和实际移动相反。
        // 这种垃圾在这里尽量忽略掉。
        switch (m_switchDir) {
          using enum Direction;
        case Left:
          m_switchTwoTapArmed = (m_xDelta > 0 && m_xDelta2 > 0);
          break;

        case Right:
          m_switchTwoTapArmed = (m_xDelta < 0 && m_xDelta2 < 0);
          break;

        case Top:
          m_switchTwoTapArmed = (m_yDelta > 0 && m_yDelta2 > 0);
          break;

        case Bottom:
          m_switchTwoTapArmed = (m_yDelta < 0 && m_yDelta2 < 0);
          break;

        default:
          break;
        }
      }
    }
  }
}

void Server::stopSwitchTwoTap()
{
  m_switchTwoTapEngaged = false;
  m_switchTwoTapArmed = false;
}

bool Server::isSwitchTwoTapStarted() const
{
  return m_switchTwoTapEngaged;
}

bool Server::shouldSwitchTwoTap() const
{
  // 双击已武装且这次敲得够快，才算第二下
  return (m_switchTwoTapArmed && m_switchTwoTapTimer.getTime() <= m_switchTwoTapDelay);
}

void Server::startSwitchWait(int32_t x, int32_t y)
{
  stopSwitchWait();
  m_switchWaitX = x;
  m_switchWaitY = y;
  m_switchWaitTimer = m_events->newOneShotTimer(m_switchWaitDelay, this);
  LOG_VERBOSE("waiting to switch");
}

void Server::stopSwitchWait()
{
  if (m_switchWaitTimer != nullptr) {
    m_events->deleteTimer(m_switchWaitTimer);
    m_switchWaitTimer = nullptr;
  }
}

bool Server::isSwitchWaitStarted() const
{
  return (m_switchWaitTimer != nullptr);
}

uint32_t Server::getCorner(const BaseClientProxy *client, int32_t x, int32_t y, int32_t size) const
{
  assert(client != nullptr);

  // 取客户端屏幕形状
  int32_t ax;
  int32_t ay;
  int32_t aw;
  int32_t ah;
  client->getShape(ax, ay, aw, ah);

  // 看 x,y 是否贴左或右边界
  int32_t xSide;
  if (x <= ax) {
    xSide = -1;
  } else if (x >= ax + aw - 1) {
    xSide = 1;
  } else {
    xSide = 0;
  }

  // 看 x,y 是否贴上或下边界
  int32_t ySide;
  if (y <= ay) {
    ySide = -1;
  } else if (y >= ay + ah - 1) {
    ySide = 1;
  } else {
    ySide = 0;
  }

  // 贴着左右边界的话，看 y 是否落在角落范围内
  if (xSide != 0) {
    if (y < ay + size) {
      return (xSide < 0) ? s_topLeftCornerMask : s_topRightCornerMask;
    } else if (y >= ay + ah - size) {
      return (xSide < 0) ? s_bottomLeftCornerMask : s_bottomRightCornerMask;
    }
  }

  // 贴着上下边界的话，看 x 是否落在角落范围内
  if (ySide != 0) {
    if (x < ax + size) {
      return (ySide < 0) ? s_topLeftCornerMask : s_bottomLeftCornerMask;
    } else if (x >= ax + aw - size) {
      return (ySide < 0) ? s_topRightCornerMask : s_bottomRightCornerMask;
    }
  }

  return s_noCornerMask;
}
