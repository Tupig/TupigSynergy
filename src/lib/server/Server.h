/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Synergy Developers
 * SPDX-FileCopyrightText: (C) 2012 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "Clipboard.h"
#include "ClipboardTypes.h"
#include "KeyTypes.h"
#include "MouseTypes.h"
#include "app/protocol/FileTransferSettings.h"
#include "base/Event.h"
#include "base/Stopwatch.h"
#include "common/NetworkProtocol.h"
#include "server/Config.h"

#include <climits>
#include <map>
#include <set>
#include <vector>

class BaseClientProxy;
class EventQueueTimer;
class PrimaryClient;
class InputFilter;
namespace synergy {
class Screen;
}
class IEventQueue;
class Thread;
class ClientListener;

//! Synergy 服务端
/*!
此类实现 Synergy 服务端的顶层处理逻辑。
*/
class Server
{
  using ServerConfig = synergy::server::Config;

public:
  //! 将光标锁定到屏幕的数据
  class LockCursorToScreenInfo : public EventData
  {
  public:
    enum State
    {
      kOff,
      kOn,
      kToggle
    };

    explicit LockCursorToScreenInfo(State state = kToggle) : m_state(state)
    {
      // 不做任何操作
    }
    ~LockCursorToScreenInfo() override = default; // 不做任何操作

  public:
    State m_state;
  };

  //! 切换到屏幕的数据
  class SwitchToScreenInfo : public EventData
  {
  public:
    explicit SwitchToScreenInfo(const std::string &screen) : m_screen(screen)
    {
      // 不做任何操作
    }
    ~SwitchToScreenInfo() override = default; // 不做任何操作

  public:
    std::string m_screen;
  };

  //! 按方向切换的数据
  class SwitchInDirectionInfo : public EventData
  {
  public:
    explicit SwitchInDirectionInfo(Direction direction) : m_direction(direction)
    {
      // 不做任何操作
    }
    ~SwitchInDirectionInfo() override = default; // 不做任何操作

  public:
    Direction m_direction;
  };

  //! 屏幕已连接的数据
  class ScreenConnectedInfo
  {
  public:
    explicit ScreenConnectedInfo(std::string screen) : m_screen(screen)
    {
      // 不做任何操作
    }

  public:
    std::string m_screen; // 原来是 char[1]
  };

  //! 键盘广播数据
  class KeyboardBroadcastInfo : public EventData
  {
  public:
    enum State
    {
      kOff,
      kOn,
      kToggle
    };

    explicit KeyboardBroadcastInfo(State state = kToggle) : m_state(state)
    {
      // 不做任何操作
    }
    KeyboardBroadcastInfo(State state, const std::string &screens) : m_state(state), m_screens(screens)
    {
      // 不做任何操作
    }
    ~KeyboardBroadcastInfo() override = default; // 不做任何操作

  public:
    State m_state;
    std::string m_screens;
  };

  /*!
  使用配置 \p config 和主屏客户端（本地屏幕）\p primaryClient
  启动服务端。客户端保留 \p primaryClient 的所有权。
  */
  Server(
      ServerConfig &config, PrimaryClient *primaryClient, synergy::Screen *screen, IEventQueue *events,
      NetworkProtocol protocol, FileTransferSettings fileTransfer
  );
  Server(Server const &) = delete;
  Server(Server &&) = delete;
  ~Server();

  Server &operator=(Server const &) = delete;
  Server &operator=(Server &&) = delete;

  //! @name manipulators
  //@{

  //! 设置配置
  /*!
  修改服务端配置。只有新配置被接受时才返回 true（配置必须包含服务端名称）。
  不再出现在配置中的客户端会断开连接。
  */
  bool setConfig(const ServerConfig &);

  //! 添加客户端
  /*!
  将 \p client 加入服务端并接管其所有权。客户端断开连接时会被销毁。
  */
  void adoptClient(BaseClientProxy *client);

  //! 断开客户端连接
  /*!
  通知客户端断开连接，但不等待实际断开。全部断开后服务端会发送断开事件；
  如果没有客户端连接，则立即发送。调用方也可以直接销毁此对象来强制断开。
  */
  void disconnect();

  //! 保存 ClientListener 指针
  void setListener(ClientListener *p)
  {
    m_clientListener = p;
  }

  //@}
  //! @name accessors
  //@{

  //! 获取网络协议
  /*!
  返回服务端使用的网络协议。
  */
  std::string protocolString() const;

  //! 获取已连接客户端数量
  /*!
  返回已连接客户端的数量，包括服务端自身。
  */
  uint32_t getNumClients() const;

  //! 获取已连接客户端列表
  /*!
  将 \c list 设为当前已连接客户端的名称。
  */
  void getClients(std::vector<std::string> &list) const;
  void sendConnectedClientsIpc() const;
  size_t getMaximumClipboardSizeBytes() const;

  //! 通知所有客户端文件拖动已开始
  /*!
  这里按协议消息命名，而不是按拖动操作命名，以便与转发调用的
  各版本代理方法（BaseClientProxy）保持一致。协议 1.5 及更高版本的客户端
  会转发消息；旧版会忽略并记录日志（ClientProxy1_0::sendDragInfo）。
  主屏是拖动的发起方，无须通知，因此跳过。
  \param fileCount 正在拖动的文件数量
  \param info 用 NUL 分隔的文件名
  \param size \p info 的字节长度
  */
  void sendDragInfo(uint32_t fileCount, const char *info, size_t size);

  //! 向所有客户端发送一个文件传输数据块
  /*!
  \param mark ChunkType 值，表示 \p data 的内容类型
  \param data 传输内容，所有权仍属于调用方
  \param dataSize \p data 的字节长度
  */
  void fileChunkSending(uint8_t mark, char *data, size_t dataSize);

  //! 向所有副屏客户端发送本地文件（先 DDRG，再 DFTR）。
  /*!
  读取 fileTransfer 设置，检查路径，然后通过 FileTransferOutbound 流式发送。
  选择为空或功能禁用时不执行操作。
  \return 已发送的内容总字节数
  */
  uint64_t sendLocalFiles(const std::vector<std::string> &paths);

  //@}

private:
  // 获取客户端的规范名称
  std::string getName(const BaseClientProxy *) const;

  // 获取主屏上有相邻屏幕的边
  uint32_t getActivePrimarySides() const;

  // 仅根据此对象的状态判断鼠标是否应锁定在当前屏幕，
  // 不考虑主屏客户端的状态。
  bool isLockedToScreenServer() const;

  // 根据此对象或主屏客户端的状态判断鼠标是否应锁定在当前屏幕。
  bool isLockedToScreen() const;
  bool hasRequiredSwitchModifiers() const;

  // 返回客户端的跳转区大小
  int32_t getJumpZoneSize(const BaseClientProxy *) const;

  // 切换当前活动屏幕
  void switchScreen(BaseClientProxy *, int32_t x, int32_t y, bool forScreenSaver);

  // 跳转到屏幕
  void jumpToScreen(BaseClientProxy *);

  // 将像素位置转换为比例，按方向选择 x 或 y。
  float mapToFraction(const BaseClientProxy *, Direction, int32_t x, int32_t y) const;

  // 将比例转换为像素位置，按方向只写入 x 或 y。
  void mapToPixel(const BaseClientProxy *, Direction, float f, int32_t &x, int32_t &y) const;

  // 如果客户端指定方向的边上有相邻屏幕，就返回 true。
  bool hasAnyNeighbor(const BaseClientProxy *, Direction) const;

  // 查找相邻屏幕，将与切换方向无关的坐标映射到相邻屏幕的坐标空间。
  BaseClientProxy *getNeighbor(const BaseClientProxy *, Direction, int32_t &x, int32_t &y) const;

  // 根据相对于源屏幕的位置，查找要进入的屏幕及其位置。
  // 如果位置离源屏幕足够远，就会跨越多个屏幕。
  // 没有合适的屏幕时返回 nullptr，且不修改 x,y。
  BaseClientProxy *mapToNeighbor(BaseClientProxy *, Direction, int32_t &x, int32_t &y) const;

  // 按需调整 x 和 y，避免沿指定方向进入客户端后落在跳转区。
  void avoidJumpZone(const BaseClientProxy *, Direction, int32_t &x, int32_t &y) const;

  // 检查是否允许切换，包括检查切换延迟等用户选项，
  // 并跟踪所需状态。允许切换时返回 true。
  bool isSwitchOkay(BaseClientProxy *dst, Direction, int32_t x, int32_t y, int32_t xActive, int32_t yActive);

  // 鼠标移到 \p x, \p y 但没有切换屏幕时，更新切换状态。
  void noSwitch(int32_t x, int32_t y);

  // 停止切换计时器
  void stopSwitch();

  // 启动双击边缘切换计时器
  void startSwitchTwoTap();

  // 如果 \p x, \p y 在触碰区域外，就准备双击边缘切换计时器
  void armSwitchTwoTap(int32_t x, int32_t y);

  // 停止双击边缘切换计时器
  void stopSwitchTwoTap();

  // 双击边缘切换计时器已启动时返回 true
  bool isSwitchTwoTapStarted() const;

  // 因双击边缘而需要切换时返回 true
  bool shouldSwitchTwoTap() const;

  // 启动延迟切换计时器
  void startSwitchWait(int32_t x, int32_t y);

  // 停止延迟切换计时器
  void stopSwitchWait();

  // 延迟切换计时器已启动时返回 true
  bool isSwitchWaitStarted() const;

  // 返回给定客户端上 x,y 所在的角落（EScreenSwitchCornerMasks），
  // 角落区域使用给定大小。
  uint32_t getCorner(const BaseClientProxy *, int32_t x, int32_t y, int32_t size) const;

  // 停止鼠标相对移动
  void stopRelativeMoves();

  // 向 \c client 发送屏幕选项
  void sendOptions(BaseClientProxy *client) const;

  // 处理配置中的选项
  void processOptions();

  bool clipboardSharingEnabled() const;

  // 事件处理函数
  void handleShapeChanged(BaseClientProxy *client);
  void handleClipboardGrabbed(const Event &event, BaseClientProxy *client);
  void handleClipboardChanged(const Event &event, BaseClientProxy *client);
  void handleKeyDownEvent(const Event &event);
  void handleKeyUpEvent(const Event &event);
  void handleKeyRepeatEvent(const Event &event);
  void handleButtonDownEvent(const Event &event);
  void handleButtonUpEvent(const Event &event);
  void handleMotionPrimaryEvent(const Event &event);
  void handleMotionSecondaryEvent(const Event &event);
  void handleWheelEvent(const Event &event);
  void handleSwitchWaitTimeout(const Event &event);
  void handleClientDisconnected(BaseClientProxy *client);
  void handleClientCloseTimeout(BaseClientProxy *client);
  void handleSwitchToScreenEvent(const Event &event);
  void handleSwitchInDirectionEvent(const Event &event);
  void handleToggleScreenEvent(const Event &);
  void handleKeyboardBroadcastEvent(const Event &event);
  void handleLockCursorToScreenEvent(const Event &event);

  //! 缓存的当前键盘布局语言代码。
  /*!
  有些平台查询布局很耗时（X11 每次都会打开显示连接），
  因此短时间内复用查询结果。
  */
  const std::string &getCurrentLanguageCached();

  // 事件处理
  void onClipboardChanged(const BaseClientProxy *sender, ClipboardID id, uint32_t seqNum);
  void onScreensaver(bool activated);
  void onKeyDown(KeyID, KeyModifierMask, KeyButton, const std::string &, const char *screens);
  void onKeyUp(KeyID, KeyModifierMask, KeyButton, const char *screens);
  void onKeyRepeat(KeyID, KeyModifierMask, int32_t, KeyButton, const std::string &);
  void onMouseDown(ButtonID);
  void onMouseUp(ButtonID);
  bool onMouseMovePrimary(int32_t x, int32_t y);
  void onMouseMoveSecondary(int32_t dx, int32_t dy);
  static double readMouseMotionScale();
  void onMouseWheel(int32_t xDelta, int32_t yDelta);

  // 将客户端加入列表并绑定事件处理函数
  bool addClient(BaseClientProxy *);

  // 从列表移除客户端并解绑事件处理函数
  bool removeClient(BaseClientProxy *);

  // 关闭客户端连接
  void closeClient(BaseClientProxy *, const char *msg);

  // 关闭不在 \p config 中的客户端连接
  void closeClients(const ServerConfig &config);

  // 关闭除主屏客户端外的所有客户端连接，不管是否完成握手
  void closeAllClients();

  // 从内部状态中移除客户端
  void removeActiveClient(BaseClientProxy *);
  void removeOldClient(BaseClientProxy *);

  // 强制光标离开 \p client
  void forceLeaveClient(const BaseClientProxy *client);

private:
  class ClipboardInfo
  {
  public:
    ClipboardInfo() = default;

  public:
    Clipboard m_clipboard;
    std::string m_clipboardData;
    std::string m_clipboardOwner;
    uint32_t m_clipboardSeqNum = 0;
  };
  // 按 clang 建议的顺序排列

  // 主屏客户端
  PrimaryClient *m_primaryClient = nullptr;

  // 当前有焦点的客户端
  BaseClientProxy *m_active = nullptr;
  // 当前配置
  ServerConfig *m_config = nullptr;

  // 缓存的布局语言代码，到期后刷新
  std::string m_languageCodeCache;
  double m_languageCodeCachedAt = -1.0;

  // 输入过滤器（来自 m_config）；
  InputFilter *m_inputFilter = nullptr;

  // 屏保启动时保存的状态
  BaseClientProxy *m_activeSaver = nullptr;

  BaseClientProxy *m_switchScreen = nullptr;
  double m_switchWaitDelay = 0.0;
  EventQueueTimer *m_switchWaitTimer = nullptr;

  // 双击边缘切换屏幕的延迟
  double m_switchTwoTapDelay = 0.0;

  // 服务端屏幕
  synergy::Screen *m_screen;

  IEventQueue *m_events = nullptr;
  size_t m_maximumClipboardSize = INT_MAX;
  ClientListener *m_clientListener = nullptr;
  Stopwatch m_switchTwoTapTimer;

  // 广播键盘事件的屏幕名称
  std::string m_keyboardBroadcastingScreens;

  // 按名称索引所有客户端（包括主屏客户端）
  using ClientList = std::map<std::string, BaseClientProxy *>;
  using ClientSet = std::set<BaseClientProxy *>;
  ClientList m_clients;
  ClientSet m_clientSet;

  // 正在等待挂断的所有旧连接
  using OldClients = std::map<BaseClientProxy *, EventQueueTimer *>;
  OldClients m_oldClients;

  // 剪贴板缓存
  ClipboardInfo m_clipboards[kClipboardEnd];

  // 用于发送给客户端的 hello 消息
  NetworkProtocol m_protocol = NetworkProtocol::Synergy;
  FileTransferSettings m_fileTransferSettings;

  // enter 消息的序号
  uint32_t m_seqNum = 0;

  // 当前活动屏幕上的鼠标位置（屏幕绝对坐标）
  int32_t m_x;
  int32_t m_y;

  // 上次鼠标移动量。win32 使用底层钩子时，会在屏幕边缘报告
  // 虚假的鼠标移动，生成与实际方向相反的移动；
  // 保存移动量可以缓解这对双击边缘的影响。
  int32_t m_xDelta = 0;
  int32_t m_yDelta = 0;
  int32_t m_xDelta2 = 0;
  int32_t m_yDelta2 = 0;
  const double m_mouseMotionScale = readMouseMotionScale();

  int32_t m_xSaver;
  int32_t m_ySaver;

  // 延迟切换屏幕的状态
  int32_t m_switchWaitX;
  int32_t m_switchWaitY;

  int32_t m_switchTwoTapZone = 3;

  // 屏幕切换检查的共享状态。所有检查始终尝试沿同一方向到达同一屏幕。
  Direction m_switchDir = Direction::NoDirection;

  bool m_switchTwoTapEngaged = false;
  bool m_switchTwoTapArmed = false;

  // 切换前需要按下的修饰键
  bool m_switchNeedsShift = false;
  bool m_switchNeedsControl = false;
  bool m_switchNeedsAlt = false;

  // 鼠标相对移动选项
  bool m_relativeMoves = false;

  // 标记是否启用广播，以及应向哪些屏幕发送广播的按键。
  bool m_keyboardBroadcasting = false;

  // 屏幕锁定（以前使用 scroll lock）
  bool m_lockedToScreen = false;

  bool m_defaultLockToScreenState = false;
  bool m_disableLockToScreen = false;
  bool m_enableClipboard = true;
};
