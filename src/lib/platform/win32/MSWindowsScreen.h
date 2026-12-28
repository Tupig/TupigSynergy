/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Deskflow Developers
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "MSWindowsHook.h"
#include "MSWindowsPowerManager.h"
#include "PlatformScreen.h"

#include <map>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

class EventQueueTimer;
class MSWindowsDesks;
class MSWindowsKeyState;
class MSWindowsScreenSaver;
class Thread;
class MSWindowsDropTarget;

//! Microsoft Windows 平台的 IPlatformScreen 实现。
class MSWindowsScreen : public PlatformScreen
{
public:
  MSWindowsScreen(bool isPrimary, bool useHooks, IEventQueue *events, bool enableLangSync = false);
  ~MSWindowsScreen() override;

  //! 被 OLE 拖放目标捕获到的路径，没有就是空的。
  /*!
  在 CF_HDROP 拖放进入或落在我们窗口上之前一直是空的。以前靠按 Escape 取消
  来填充这份列表的取巧做法没有恢复：调用方不能指望跨屏幕拖放会自动填好它。
  */
  [[nodiscard]] const std::vector<std::string> &draggingPaths() const;

  //! 取走并清空捕获到的路径（用于一次性的向外传输）。
  /*!
  左键按下时，短暂地在光标处提供 OLE 拖放窗口并泵消息，好让 DragEnter 填好
  路径列表。不会合成 Escape 或松键（上游把那套捕获手法当成不可靠删掉了）。
  返回拖放目标此后持有的内容。
  */
  std::vector<std::string> takeDraggingPaths() override;

  //! 对收到的文件发起 OLE 拖放，让用户能拖进资源管理器。
  bool startDraggingFiles(const std::vector<std::string> &paths) override;

  //! @name 修改器
  //@{

  //! 初始化
  /*!
  保存应用的 HINSTANCE。WinMain \b 必须 用收到的 HINSTANCE 调用它。
  */
  static void init(HINSTANCE);

  //@}
  //! @name 访问器
  //@{

  //! 取实例句柄
  /*!
  返回传给 init() 的应用实例句柄。
  */
  static HINSTANCE getWindowInstance();

  //@}

  // IScreen 接口实现
  void *getEventTarget() const override;
  bool getClipboard(ClipboardID id, IClipboard *) const override;
  void getShape(int32_t &x, int32_t &y, int32_t &width, int32_t &height) const override;
  void getCursorPos(int32_t &x, int32_t &y) const override;

  /**
   * \brief 取本机上光标的位置
   * \param pos 用来存放光标位置的对象
   * \return 成功返回 true
   */
  virtual bool getThisCursorPos(LPPOINT pos);
  /**
   * \brief 设置本机上光标的位置
   * \param x 光标的 x 坐标
   * \param y 光标的 y 坐标
   * \return 成功返回 true
   */
  virtual bool setThisCursorPos(int x, int y);

  /**
   * \brief 尝试切换到鼠标当前所在的那个桌面
   */
  virtual void updateDesktopThread();

  // IPrimaryScreen 接口实现
  void reconfigure(uint32_t activeSides) override;
  uint32_t activeSides() override;
  void warpCursor(int32_t x, int32_t y) override;
  uint32_t registerHotKey(KeyID key, KeyModifierMask mask) override;
  void unregisterHotKey(uint32_t id) override;
  void fakeInputBegin() override;
  void fakeInputEnd() override;
  int32_t getJumpZoneSize() const override;
  bool isAnyMouseButtonDown(uint32_t &buttonID) const override;
  void getCursorCenter(int32_t &x, int32_t &y) const override;

  // ISecondaryScreen 接口实现
  void fakeMouseButton(ButtonID id, bool press) override;
  void fakeMouseMove(int32_t x, int32_t y) override;
  void fakeMouseRelativeMove(int32_t dx, int32_t dy) const override;
  void fakeMouseWheel(ScrollDelta delta) const override;

  // IKeyState 接口实现
  virtual void updateKeys();
  void fakeKeyDown(KeyID id, KeyModifierMask mask, KeyButton button, const std::string &lang) override;
  bool fakeKeyRepeat(KeyID id, KeyModifierMask mask, int32_t count, KeyButton button, const std::string &lang) override;
  bool fakeKeyUp(KeyButton button) override;
  void fakeAllKeysUp() override;

  // IPlatformScreen 接口实现
  void enable() override;
  void disable() override;
  void enter() override;
  bool canLeave() override;
  void leave() override;
  bool setClipboard(ClipboardID, const IClipboard *) override;
  void checkClipboards() override;
  void openScreensaver(bool notify) override;
  void closeScreensaver() override;
  void screensaver(bool activate) override;
  void resetOptions() override;
  void setOptions(const OptionsList &options) override;
  void setSequenceNumber(uint32_t) override;
  bool isPrimary() const override;
  std::string getSecureInputApp() const override;

protected:
  // IPlatformScreen 接口实现
  void handleSystemEvent(const Event &event) override;
  void updateButtons() override;
  IKeyState *getKeyState() const override;

  // 直接向系统模拟一次本地按键
  void fakeLocalKey(KeyButton button, bool press) const;

private:
  // 初始化与关闭相关的操作
  HCURSOR createBlankCursor() const;
  void destroyCursor(HCURSOR cursor) const;
  ATOM createWindowClass() const;
  ATOM createDeskWindowClass(bool isPrimary) const;
  void destroyClass(ATOM windowClass) const;
  HWND createWindow(ATOM windowClass, const wchar_t *name) const;
  HWND createDropWindow(ATOM windowClass) const;
  void destroyWindow(HWND) const;

  //! 在光标处提供拖放窗口，并短暂泵一下消息。
  void offerDropWindowAtCursor();

  //! 以本屏幕的名义投递一个事件。
  /*!
  和其它平台屏幕上的同类入口一样是 public 的：这是屏幕的事件转发约定，
  平台辅助代码和测试都用它，而不是直接伸手进窗口消息分发里。
  */
  void sendEvent(EventTypes type, void * = nullptr);

private:
  void sendClipboardEvent(EventTypes type, ClipboardID id);

  // 在消息被分发之前处理。返回 true 表示这条消息不该被分发。
  bool onPreDispatch(HWND, UINT, WPARAM, LPARAM);

  // 在消息被分发之前处理（主屏）。返回 true 表示这条消息不该被分发。
  bool onPreDispatchPrimary(HWND, UINT, WPARAM, LPARAM);

  // 在消息被分发之前处理（副屏）。返回 true 表示这条消息不该被分发。
  bool onPreDispatchSecondary(HWND, UINT, WPARAM, LPARAM);

  // 处理消息。返回 true 表示已处理，并且可以选择性地设置
  // \c *result（默认为 0）。
  bool onEvent(HWND, UINT, WPARAM, LPARAM, LRESULT *result);

  // 消息处理函数
  bool onMark(uint32_t mark);
  bool onKey(WPARAM, LPARAM);
  bool onHotKey(WPARAM, LPARAM);
  bool onMouseButton(WPARAM, LPARAM);
  bool onMouseMove(int32_t x, int32_t y);
  bool onMouseWheel(int32_t xDelta, int32_t yDelta);
  bool onScreensaver(bool activated);
  bool onDisplayChange();
  void onClipboardChange();

  // 挪动光标，但不清空已排队的消息
  void warpCursorNoFlush(int32_t x, int32_t y);

  // 丢弃已投递的消息
  void nextMark();

  // 判断事件是否应该被忽略
  bool ignore() const;

  // 更新屏幕尺寸缓存
  void updateScreenShape();

  // 定时器回调里的修补动作
  void handleFixes();

  // 修复剪贴板查看器链
  void fixClipboardViewer();

  // 启用/停用特殊按键组合，好让我们能截住或放行它们
  void enableSpecialKeys(bool) const;

  // 把按钮事件映射成按钮 ID
  ButtonID mapButtonFromEvent(WPARAM msg, LPARAM button) const;

  // 把按钮事件映射成按下（true）或松开（false）
  bool mapPressFromEvent(WPARAM msg, LPARAM button) const;

  // 更新按键状态的任务
  void updateKeysCB(const void *);

  // 判断鼠标是否被系统藏起来了。
  // 如果是，并且当前在副屏上，就打开鼠标键把光标显示出来。
  // 以前我们在不需要的时候会恢复旧的鼠标键设置，结果导致光标永久隐藏——哪怕系统
  // 上插着真鼠标也一样。这可能是 Windows 的 bug，但丢了鼠标简直是灾难，
  // 所以我们不该冒这个险。
  void setupMouseKeys();

  // 打开鼠标键这个辅助功能，确保光标能显示出来。
  void updateMouseKeys();

  // 我们的窗口过程
  static LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);

  // 保存鼠标的上一个位置，用来算下一次的移动增量
  void saveMousePosition(int32_t x, int32_t y);

  // 判断是不是修饰键的重复消息
  bool isModifierRepeat(KeyModifierMask oldState, KeyModifierMask state, WPARAM wParam) const;

private:
  struct HotKeyItem
  {
  public:
    HotKeyItem(UINT vk, UINT modifiers);

    UINT getVirtualKey() const;

    bool operator<(const HotKeyItem &) const;

  private:
    UINT m_keycode;
    UINT m_mask;
  };
  using HotKeyMap = std::map<uint32_t, HotKeyItem>;
  using HotKeyIDList = std::vector<uint32_t>;
  using HotKeyToIDMap = std::map<HotKeyItem, uint32_t>;
  using PrimaryKeyDownList = std::vector<KeyButton>;

  static HINSTANCE s_windowInstance;

  // 本屏幕是否被当作主屏使用
  bool m_isPrimary;

  // 不装钩子时为 true（调试用）
  bool m_useHooks;

  // 鼠标是否已进入本屏幕
  bool m_isOnScreen;

  // 屏幕是否已启用
  bool m_isEnabled = false;

  // 我们自己的资源
  ATOM m_class = 0;

  // 屏幕尺寸相关
  int32_t m_x = 0;
  int32_t m_y = 0;
  int32_t m_w = 0;
  int32_t m_h = 0;
  int32_t m_xCenter = 0;
  int32_t m_yCenter = 0;

  // 系统看起来接了多个显示器时为 true
  bool m_multimon = false;

  // 鼠标的上一个位置
  int32_t m_xCursor = 0;
  int32_t m_yCursor = 0;

  // 上一次剪贴板的序号
  uint32_t m_sequenceNumber = 0;

  // 用来丢弃已经不需要的排队消息
  uint32_t m_mark = 0;
  uint32_t m_markReceived = 0;

  // 主循环所在线程的 ID
  DWORD m_threadID;

  // 周期性检查那些必须轮询的东西用的定时器
  EventQueueTimer *m_fixTimer = nullptr;

  // 离开主屏时使用的键盘布局
  HKL m_keyLayout = nullptr;

  // 屏保相关
  MSWindowsScreenSaver *m_screensaver = nullptr;
  bool m_screensaverNotify = false;
  bool m_screensaverActive = false;

  // 剪贴板相关。我们的窗口主要用作剪贴板的所有者，
  // 同时也是剪贴板查看器链上的一环。
  HWND m_window = nullptr;
  DWORD m_clipboardSequenceNumber = 0;
  bool m_ownClipboard = false;

  // 注册在 m_dropWindow 上的 OLE 拖放目标（用来捕获文件拖放）。
  HWND m_dropWindow = nullptr;
  static constexpr int m_dropWindowSize = 20;
  MSWindowsDropTarget *m_dropTarget = nullptr;

  // 每个桌面一个对象，外加一个条件变量跟它通信
  MSWindowsDesks *m_desks = nullptr;

  // 键盘相关
  MSWindowsKeyState *m_keyState = nullptr;

  // 热键相关
  HotKeyMap m_hotKeys;
  HotKeyIDList m_oldHotKeyIDs;
  HotKeyToIDMap m_hotKeyToIDMap;

  // 按钮状态表
  bool m_buttons[NumButtonIDs];

  // m_hasMouse 为 true 表示系统上接了鼠标，或者鼠标键正在模拟一个。
  // 我们跟踪它，是为了在用户进入本屏幕时强制把光标显示出来。
  bool m_hasMouse;

  bool m_gotMouseKeys = false;
  MOUSEKEYS m_mouseKeys;

  MSWindowsHook m_hook;

  static MSWindowsScreen *s_screen;

  IEventQueue *m_events;

  std::string m_desktopPath;

  PrimaryKeyDownList m_primaryKeyDownList;
  MSWindowsPowerManager m_powerManager;
};
