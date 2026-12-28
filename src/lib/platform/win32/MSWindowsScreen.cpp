/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 - 2026 Synergy Developers
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsScreen.h"

#include "App.h"
#include "ClientApp.h"
#include "Clipboard.h"
#include "KeyMap.h"
#include "MSWindowsClipboard.h"
#include "MSWindowsDesks.h"
#include "MSWindowsDropTarget.h"
#include "MSWindowsEventQueueBuffer.h"
#include "MSWindowsKeyState.h"
#include "MSWindowsScreenSaver.h"
#include "ScreenException.h"
#include "Win32DropData.h"
#include "arch/Arch.h"
#include "arch/win32/ArchMiscWindows.h"
#include "arch/win32/XArchWindows.h"
#include "base/IEventQueue.h"
#include "base/Log.h"
#include "base/TMethodJob.h"
#include "client/Client.h"
#include "common/Constants.h"
#include "common/Settings.h"

#include <Shlobj.h>
#include <algorithm>
#include <comutil.h>
#include <string.h>

// 压掉 GetVersionEx 的警告：本编译单元间接用到了它。
#pragma warning(disable : 4996)

//
// 加上向后兼容的多显示器支持（顺便压掉假警告）。
// 据我所知 MinGW 上还不支持。
//
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4706) // 条件表达式里做赋值
#define COMPILE_MULTIMON_STUBS
#include <multimon.h>
#pragma warning(pop)
#endif

// X 键相关
#if !defined(WM_XBUTTONDOWN)
#define WM_XBUTTONDOWN 0x020B
#define WM_XBUTTONUP 0x020C
#define WM_XBUTTONDBLCLK 0x020D
#define WM_NCXBUTTONDOWN 0x00AB
#define WM_NCXBUTTONUP 0x00AC
#define WM_NCXBUTTONDBLCLK 0x00AD
#define MOUSEEVENTF_XDOWN 0x0080
#define MOUSEEVENTF_XUP 0x0100
#define XBUTTON1 0x0001
#define XBUTTON2 0x0002
#endif
#if !defined(VK_XBUTTON1)
#define VK_XBUTTON1 0x05
#define VK_XBUTTON2 0x06
#endif

// WM_POWERBROADCAST 相关
#if !defined(PBT_APMRESUMEAUTOMATIC)
#define PBT_APMRESUMEAUTOMATIC 0x0012
#endif

//
// MSWindowsScreen
//

HINSTANCE MSWindowsScreen::s_windowInstance = nullptr;
MSWindowsScreen *MSWindowsScreen::s_screen = nullptr;

MSWindowsScreen::MSWindowsScreen(bool isPrimary, bool useHooks, IEventQueue *events, bool enableLangSync)
    : PlatformScreen(events),
      m_isPrimary(isPrimary),
      m_useHooks(useHooks),
      m_isOnScreen(m_isPrimary),
      m_hasMouse(GetSystemMetrics(SM_MOUSEPRESENT) != 0),
      m_events(events)
{
  LOG_DEBUG("settting up %s screen", m_isPrimary ? "primary" : "secondary");

  assert(s_windowInstance != nullptr);
  assert(s_screen == nullptr);

  s_screen = this;
  bool oleInitialized = false;
  try {
    if (m_isPrimary && m_useHooks) {
      m_hook.loadLibrary();
    }

    m_screensaver = new MSWindowsScreenSaver();
    m_desks = new MSWindowsDesks(
        m_isPrimary, m_useHooks, m_screensaver, m_events,
        new TMethodJob<MSWindowsScreen>(this, &MSWindowsScreen::updateKeysCB)
    );
    m_keyState = new MSWindowsKeyState(
        m_desks, getEventTarget(), m_events, AppUtil::instance().getKeyboardLayoutList(), enableLangSync
    );

    updateScreenShape();
    m_class = createWindowClass();
    m_window = createWindow(m_class, LPCWSTR(kAppName));
    setupMouseKeys();
    LOG_DEBUG("screen shape: %d,%d %dx%d %s", m_x, m_y, m_w, m_h, m_multimon ? "(multi-monitor)" : "");
    LOG_DEBUG("window is 0x%08x", m_window);

    if (Settings::value(Settings::Core::PreventSleep).toBool()) {
      m_powerManager.disableSleep();
    }

    oleInitialized = SUCCEEDED(OleInitialize(0));

    // 单独的拖放窗口：主窗口只有 1x1，没法当 OLE 拖放目标。
    // RegisterDragDrop 要求先做过 OleInitialize。
    m_dropWindow = createDropWindow(m_class);
    m_dropTarget = new MSWindowsDropTarget();
    const HRESULT dropHr = RegisterDragDrop(m_dropWindow, m_dropTarget);
    if (FAILED(dropHr)) {
      LOG_ERR("RegisterDragDrop failed: 0x%08lx", dropHr);
      m_dropTarget->Release();
      m_dropTarget = nullptr;
      destroyWindow(m_dropWindow);
      m_dropWindow = nullptr;
    }
  } catch (...) {
    if (m_dropTarget != nullptr) {
      if (m_dropWindow != nullptr) {
        RevokeDragDrop(m_dropWindow);
      }
      m_dropTarget->Release();
      m_dropTarget = nullptr;
    }
    destroyWindow(m_dropWindow);
    m_dropWindow = nullptr;
    if (oleInitialized) {
      OleUninitialize();
    }
    delete m_keyState;
    delete m_desks;
    delete m_screensaver;
    destroyWindow(m_window);
    destroyClass(m_class);
    s_screen = nullptr;
    throw;
  }

  // 安装事件处理器
  m_events->addHandler(EventTypes::System, m_events->getSystemTarget(), [this](const auto &e) {
    handleSystemEvent(e);
  });

  // 安装平台事件队列
  m_events->adoptBuffer(new MSWindowsEventQueueBuffer(m_events));
}

MSWindowsScreen::~MSWindowsScreen()
{
  assert(s_screen != nullptr);

  disable();
  m_events->adoptBuffer(nullptr);
  m_events->removeHandler(EventTypes::System, m_events->getSystemTarget());
  delete m_keyState;
  delete m_desks;
  delete m_screensaver;

  if (m_dropTarget != nullptr) {
    if (m_dropWindow != nullptr) {
      RevokeDragDrop(m_dropWindow);
    }
    m_dropTarget->Release();
    m_dropTarget = nullptr;
  }
  destroyWindow(m_dropWindow);
  m_dropWindow = nullptr;

  destroyWindow(m_window);
  destroyClass(m_class);

  OleUninitialize();

  s_screen = nullptr;
}

void MSWindowsScreen::init(HINSTANCE windowInstance)
{
  assert(s_windowInstance == nullptr);
  assert(windowInstance != nullptr);

  s_windowInstance = windowInstance;
}

HINSTANCE
MSWindowsScreen::getWindowInstance()
{
  return s_windowInstance;
}

void MSWindowsScreen::enable()
{
  LOG_DEBUG("enabling %s screen", m_isPrimary ? "primary" : "secondary");
  m_isEnabled = true;

  assert(m_isOnScreen == m_isPrimary);

  // 有些东西得靠轮询来修补
  m_fixTimer = m_events->newTimer(1.0, nullptr);
  m_events->addHandler(EventTypes::Timer, m_fixTimer, [this](const auto &) { handleFixes(); });

  // 装上剪贴板监听
  if (!AddClipboardFormatListener(m_window)) {
    LOG_WARN("failed to add the clipboard format listener: %d", GetLastError());
  }

  // 跟踪当前活动的桌面，并（重新）安装钩子
  m_desks->enable();

  if (m_isPrimary) {
    // 设置跳转区
    m_hook.setZone(m_x, m_y, m_w, m_h, getJumpZoneSize());

    // 监视跳转区
    m_hook.setMode(kHOOK_WATCH_JUMP_ZONE);
  }
}

void MSWindowsScreen::disable()
{
  // 幂等：同一个操作重复跑，结果一样。配对的 enable() 可能已经被撤销过。
  //
  // Screen::~Screen() 会先停用平台屏幕（由它自己的 m_enabled 把关）再删掉它，
  // 而 ~MSWindowsScreen() 又会无条件调一次 disable()。没有这道判断的话，
  // 正常关闭流程会两次进到下面这段，把每一步拆解都重跑一遍：desks->disable()、
  // 钩子模式、按键状态、修补定时器，还有 RemoveClipboardFormatListener()。
  // 重复移除剪贴板监听就是能看到的症状——移除一个早就没注册的监听会失败，
  // 报 ERROR_INVALID_PARAMETER (87)，于是打出一条警告，让人以为剪贴板出了问题，
  // 其实什么都没有。其它重复调用碰巧能忍，但同样不是有意为之。
  //
  // 下面释放的每个资源，析构函数里也都会释放，或者本身就空指针安全，
  // 所以提前 return 不会漏掉任何清理。
  if (!m_isEnabled) {
    LOG_DEBUG("screen already disabled, skipping");
    return;
  }

  LOG_DEBUG("disabling %s screen", m_isPrimary ? "primary" : "secondary");
  m_isEnabled = false;

  // 停止跟踪活动桌面
  m_desks->disable();

  if (m_isPrimary) {
    // 停用钩子
    m_hook.setMode(kHOOK_DISABLE);

    // 在 win95 系列上重新启用特殊按键序列
    enableSpecialKeys(true);
  }

  // 通知按键状态
  m_keyState->disable();

  // 停止监听剪贴板
  if (!RemoveClipboardFormatListener(m_window)) {
    LOG_WARN("failed to remove the clipboard format listener: %d", GetLastError());
  }

  // 卸掉修补定时器
  if (m_fixTimer != nullptr) {
    m_events->removeHandler(EventTypes::Timer, m_fixTimer);
    m_events->deleteTimer(m_fixTimer);
    m_fixTimer = nullptr;
  }

  m_isOnScreen = m_isPrimary;
}

void MSWindowsScreen::enter()
{
  m_desks->enter();
  if (m_isPrimary) {
    // 在 win95 系列上启用特殊按键序列
    enableSpecialKeys(true);

    // 监视跳转区
    m_hook.setMode(kHOOK_WATCH_JUMP_ZONE);

    // 此刻之前的消息全部作废
    nextMark();

    m_primaryKeyDownList.clear();
  } else {
    // 进入副屏。确保没有屏保在跑，屏幕也不在省电模式。
    ArchMiscWindows::wakeupDisplay();

    if (m_screensaver != nullptr && m_screensaverActive) {
      m_screensaver->deactivate();
      m_screensaverActive = 0;
    }
  }

  // 现在已经在屏幕上了
  m_isOnScreen = true;
  setupMouseKeys();
}

bool MSWindowsScreen::canLeave()
{
  POINT pos;
  if (!getThisCursorPos(&pos)) {
    // 拿不到光标位置时就不允许离开屏幕；否则光标一旦离开屏幕，
    // 这块屏幕就再也进不去了。
    LOG_DEBUG("unable to leave screen, cursor position not available");
    return false;
  }

  return true;
}

void MSWindowsScreen::leave()
{
  // 取前台窗口的键盘布局。转发给客户端的按键就用这个布局来翻译。
  m_keyLayout = AppUtilWindows::instance().getCurrentKeyboardLayout();

  // 把键盘布局告诉按键映射器
  m_keyState->setKeyLayout(m_keyLayout);

  // 告诉桌面对象我们正要离开，顺便把键盘布局给它
  m_desks->leave(m_keyLayout);

  if (m_isPrimary) {
    LOG_VERBOSE("centering cursor on leave: %+d, %+d", m_xCenter, m_yCenter);
    warpCursor(m_xCenter, m_yCenter);

    // 在 win95 系列上停用特殊按键序列
    enableSpecialKeys(false);

    // 此刻之前的消息全部作废
    nextMark();

    // 记住修饰键状态。这个状态和内部键盘状态是一致的。
    m_keyState->saveModifiers();

    m_hook.setMode(kHOOK_RELAY_EVENTS);

    m_primaryKeyDownList.clear();
    for (KeyButton i = 0; i < IKeyState::s_numButtons; ++i) {
      if (m_keyState->isKeyDown(i)) {
        m_primaryKeyDownList.push_back(i);
        LOG_VERBOSE("key button %d is down before leaving to another screen", i);
      }
    }
  }

  // 现在离开屏幕了
  m_isOnScreen = false;
}

bool MSWindowsScreen::setClipboard(ClipboardID, const IClipboard *src)
{
  MSWindowsClipboard dst(m_window);
  if (src != nullptr) {
    // 保存剪贴板数据
    return Clipboard::copy(&dst, src);
  } else {
    // 宣告对剪贴板的所有权
    if (!dst.open(0)) {
      return false;
    }
    dst.empty();
    dst.close();
    return true;
  }
}

void MSWindowsScreen::checkClipboards()
{
  // 如果我们以为剪贴板归自己，其实不是，那就是有人在这块屏幕上
  // 趁我们不注意把剪贴板抢走了。得告诉服务端：这块屏幕抢到了剪贴板。
  //
  // 这是在绕剪贴板查看器链的 bug。NT 有时候就是死活不发
  // WM_DRAWCLIPBOARD 消息，重启才能好。既然我们不想剪贴板一直坏到
  // 下次重启，就多做这一道检查。其它屏幕上要等我们离开才会看到
  // 新的剪贴板归属，但至少剪贴板本身能用。
  if (m_ownClipboard && !MSWindowsClipboard::isOwnedBySynergy()) {
    LOG_DEBUG("clipboard changed: lost ownership and no notification received");
    m_ownClipboard = false;
    sendClipboardEvent(EventTypes::ClipboardGrabbed, kClipboardClipboard);
    sendClipboardEvent(EventTypes::ClipboardGrabbed, kClipboardSelection);
  }
}

void MSWindowsScreen::openScreensaver(bool notify)
{
  assert(m_screensaver != nullptr);

  m_screensaverNotify = notify;
  if (m_screensaverNotify) {
    m_desks->installScreensaverHooks(true);
  } else if (m_screensaver) {
    m_screensaver->disable();
  }
}

void MSWindowsScreen::closeScreensaver()
{
  if (m_screensaver != nullptr) {
    if (m_screensaverNotify) {
      m_desks->installScreensaverHooks(false);
    } else {
      m_screensaver->enable();
    }
  }
  m_screensaverNotify = false;
}

void MSWindowsScreen::screensaver(bool activate)
{
  assert(m_screensaver != nullptr);
  if (m_screensaver == nullptr)
    return;

  if (activate) {
    m_screensaver->activate();
  } else {
    m_screensaver->deactivate();
  }
}

void MSWindowsScreen::resetOptions()
{
  m_desks->resetOptions();
}

void MSWindowsScreen::setOptions(const OptionsList &options)
{
  m_desks->setOptions(options);
}

void MSWindowsScreen::setSequenceNumber(uint32_t seqNum)
{
  m_sequenceNumber = seqNum;
}

bool MSWindowsScreen::isPrimary() const
{
  return m_isPrimary;
}

void *MSWindowsScreen::getEventTarget() const
{
  return const_cast<MSWindowsScreen *>(this);
}

bool MSWindowsScreen::getClipboard(ClipboardID, IClipboard *dst) const
{
  MSWindowsClipboard src(m_window);
  Clipboard::copy(dst, &src);
  return true;
}

void MSWindowsScreen::getShape(int32_t &x, int32_t &y, int32_t &w, int32_t &h) const
{
  assert(m_class != 0);

  x = m_x;
  y = m_y;
  w = m_w;
  h = m_h;
}

void MSWindowsScreen::getCursorPos(int32_t &x, int32_t &y) const
{
  m_desks->getCursorPos(x, y);
}

/*
 * getThisCursorPos 和 setThisCursorPos 会试着跟系统协商取/设鼠标位置，
 * 但在登录界面上，因为本进程装了钩子，可能怎么绕都绕不开。这两个函数
 * 虽然没解决当时那个问题（#5294），还是留着吧。
 */
bool MSWindowsScreen::getThisCursorPos(LPPOINT pos)
{
  auto result = GetCursorPos(pos);
  if (!result) {
    LOG_DEBUG("could not get cursor pos, error: %s", windowsErrorToString(GetLastError()).c_str());

    LOG_DEBUG("retrying get cursor pos");
    result = GetCursorPos(pos);
    if (!result) {
      LOG_DEBUG("could not get cursor pos, error: %s", windowsErrorToString(GetLastError()).c_str());

      updateDesktopThread();
    }
  }

  return result;
}

bool MSWindowsScreen::setThisCursorPos(int x, int y)
{
  auto result = SetCursorPos(x, y);
  if (!result) {
    LOG_DEBUG("could not set cursor pos, error: %s", windowsErrorToString(GetLastError()).c_str());

    LOG_DEBUG("retrying to set cursor pos");
    result = SetCursorPos(x, y);
    if (!result) {
      LOG_DEBUG("could not set cursor pos, error: %s", windowsErrorToString(GetLastError()).c_str());

      updateDesktopThread();
    }
  }

  return result;
}

void MSWindowsScreen::updateDesktopThread()
{
  LOG_DEBUG("updating desktop thread");

  HDESK hDesk = OpenInputDesktop(0, true, GENERIC_ALL);
  if (hDesk == nullptr) {
    LOG_DEBUG("could not open input desktop, error: %s", windowsErrorToString(GetLastError()).c_str());
    return;
  }

  if (!SetThreadDesktop(hDesk)) {
    LOG_DEBUG("could not set thread desktop, error: %s", windowsErrorToString(GetLastError()).c_str());
  }

  if (!CloseDesktop(hDesk)) {
    LOG_DEBUG("could not close desktop, error: %s", windowsErrorToString(GetLastError()).c_str());
  }
}

void MSWindowsScreen::reconfigure(uint32_t activeSides)
{
  assert(m_isPrimary);
  const static auto sidesText = sidesMaskToString(activeSides);
  LOG_DEBUG("active sides: %s (0x%02x)", sidesText.c_str(), activeSides);
  m_hook.setSides(activeSides);
}

uint32_t MSWindowsScreen::activeSides()
{
  return m_hook.getSides();
}

void MSWindowsScreen::nextMark()
{
  // 推下一个标记
  ++m_mark;

  // 在消息队列里标出标记发生变化的位置
  PostThreadMessage(GetCurrentThreadId(), SYNERGY_MSG_MARK, m_mark, 0);
}

bool MSWindowsScreen::ignore() const
{
  return (m_mark != m_markReceived);
}

void MSWindowsScreen::handleFixes()
{
  // 修复剪贴板链
  fixClipboardViewer();

  // 键盘布局变了就更新按键
  if (m_keyState->didGroupsChange()) {
    updateKeys();
  }
}

void MSWindowsScreen::fixClipboardViewer()
{
  // XXX -- 这段先停用。不知怎么搞的，它会让 WM_DRAWCLIPBOARD 处理器无限递归。
  // 要么是我们把消息发给了自己的窗口，要么是链上某个下游窗口把消息转发回了
  // 我们的窗口，或者转给了上游某个窗口。我想不通这怎么可能发生。
  // 出无限递归的那段代码里并没有 m_nextClipboardWindow = nullptr，加上也许能
  // 修好这个 bug，但我表示怀疑。
  /*
      ChangeClipboardChain(m_window, m_nextClipboardWindow);
      m_nextClipboardWindow = nullptr;
      m_nextClipboardWindow = SetClipboardViewer(m_window);
  */
}

void MSWindowsScreen::enableSpecialKeys(bool) const
{
}

void MSWindowsScreen::updateKeysCB(const void *)
{
  // 记下我们以为按着的那些键
  bool down[IKeyState::s_numButtons];
  bool sendFixes = (isPrimary() && !m_isOnScreen);
  if (sendFixes) {
    for (KeyButton i = 0; i < IKeyState::s_numButtons; ++i) {
      down[i] = m_keyState->isKeyDown(i);
    }
  }

  // 需要的话更新布局
  if (m_keyState->didGroupsChange()) {
    PlatformScreen::updateKeyMap();
  }

  // 现在更新键盘状态
  PlatformScreen::updateKeyState();

  // 找出那些我们以为按着、现在却认为已经松开的键，
  // 给当前活动的客户端补发松开事件。
  if (sendFixes) {
    KeyModifierMask mask = pollActiveModifiers();
    for (KeyButton i = 0; i < IKeyState::s_numButtons; ++i) {
      if (down[i] && !m_keyState->isKeyDown(i)) {
        m_keyState->sendKeyEvent(getEventTarget(), false, false, kKeyNone, mask, 1, i);
      }
    }
  }
}

//
// MSWindowsScreen::HotKeyItem
//

MSWindowsScreen::HotKeyItem::HotKeyItem(UINT keycode, UINT mask) : m_keycode(keycode), m_mask(mask)
{
  // 什么都不做
}

UINT MSWindowsScreen::HotKeyItem::getVirtualKey() const
{
  return m_keycode;
}

bool MSWindowsScreen::HotKeyItem::operator<(const HotKeyItem &x) const
{
  return (m_keycode < x.m_keycode || (m_keycode == x.m_keycode && m_mask < x.m_mask));
}

std::string MSWindowsScreen::getSecureInputApp() const
{
  // Windows 上忽略
  return "";
}
