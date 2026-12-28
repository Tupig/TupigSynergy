/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2011 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsHook.h"
#include "MSWindowsPolicies.h"
#include "ScreenException.h"
#include "base/DirectionTypes.h"
#include "base/Log.h"

#ifndef WM_MOUSEHWHEEL
#define WM_MOUSEHWHEEL 0x020E
#endif

static const char *g_name = "dfwhook";

static DWORD g_processID = 0;
static DWORD g_threadID = 0;
static HHOOK g_getMessage = nullptr;
static HHOOK g_keyboardLL = nullptr;
static HHOOK g_mouseLL = nullptr;
static bool g_screenSaver = false;
static EHookMode g_mode = kHOOK_DISABLE;
static uint32_t g_zoneSides = 0;
static int32_t g_zoneSize = 0;
static int32_t g_xScreen = 0;
static int32_t g_yScreen = 0;
static int32_t g_wScreen = 0;
static int32_t g_hScreen = 0;
static WPARAM g_deadVirtKey = 0;
static WPARAM g_deadRelease = 0;
static LPARAM g_deadLParam = 0;
static BYTE g_deadKeyState[256] = {0};
static BYTE g_keyState[256] = {0};
static DWORD g_hookThread = 0;
static bool g_fakeServerInput = false;
static BOOL g_isPrimary = TRUE;

MSWindowsHook::~MSWindowsHook()
{
  cleanup();

  if (g_processID == GetCurrentProcessId()) {
    uninstall();
    uninstallScreenSaver();
    g_processID = 0;
  }
}

void MSWindowsHook::loadLibrary()
{
  if (g_processID == 0) {
    g_processID = GetCurrentProcessId();
  }

  // 初始化库。
  if (init(GetCurrentThreadId()) == 0) {
    LOG_ERR("failed to init %s.dll, another program may be using it", g_name);
    LOG_INFO(QT_TRANSLATE_NOOP("EngineLogMessages", "restarting your computer may solve this error"));
    throw ScreenOpenFailureException();
  }
}

int MSWindowsHook::init(DWORD threadID)
{
  // 试着打开上次调用 init() 的进程，看它还活着，还是崩溃后没清理。
  if (g_processID != 0 && g_processID != GetCurrentProcessId()) {
    HANDLE process = OpenProcess(STANDARD_RIGHTS_REQUIRED, FALSE, g_processID);
    if (process != nullptr) {
      // 旧进程（多半）还在，所以拒绝重新初始化本 DLL，免得把它从旧进程手里
      // 抢过来。
      int result = CloseHandle(process);
      if (result == false) {
        return 0;
      }
    }

    // 替旧进程收尾。系统应该已经把钩子摘掉了，我们只需重置自己的状态。
    g_processID = GetCurrentProcessId();
    g_threadID = 0;
    g_getMessage = nullptr;
    g_keyboardLL = nullptr;
    g_mouseLL = nullptr;
    g_screenSaver = false;
  }

  // 存下线程 id，之后往这个线程的消息队列投消息。
  g_threadID = threadID;

  // 设置默认值。
  g_mode = kHOOK_DISABLE;
  g_zoneSides = 0;
  g_zoneSize = 0;
  g_xScreen = 0;
  g_yScreen = 0;
  g_wScreen = 0;
  g_hScreen = 0;

  return 1;
}

int MSWindowsHook::cleanup()
{
  if (g_processID == GetCurrentProcessId()) {
    g_threadID = 0;
  }

  return 1;
}

void MSWindowsHook::setSides(uint32_t sides)
{
  g_zoneSides = sides;
}

uint32_t MSWindowsHook::getSides()
{
  return g_zoneSides;
}

void MSWindowsHook::setZone(int32_t x, int32_t y, int32_t w, int32_t h, int32_t jumpZoneSize)
{
  g_zoneSize = jumpZoneSize;
  g_xScreen = x;
  g_yScreen = y;
  g_wScreen = w;
  g_hScreen = h;
}

void MSWindowsHook::setMode(EHookMode mode)
{
  if (mode == g_mode) {
    // 没有变化。
    return;
  }
  g_mode = mode;
}

static void keyboardGetState(BYTE keys[256], DWORD vkCode, bool kf_up)
{
  // 必须用 GetAsyncKeyState() 而不是 GetKeyState()：大部分按键我们不放行，
  // 同步的事件状态就不会更新。之所以不放行，是因为某些修饰键有副作用，比如
  // Alt 和 Windows 键。
  if (vkCode < 0 || vkCode >= 256) {
    return;
  }

  // 自己维护一份按键状态，以防 GetAsyncKeyState() 出错。
  g_keyState[vkCode] = kf_up ? 0 : 0x80;
  g_keyState[VK_SHIFT] = g_keyState[VK_LSHIFT] | g_keyState[VK_RSHIFT];

  SHORT key;
  // 试探 GetAsyncKeyState() 说的是不是实话。
  key = GetAsyncKeyState(vkCode);

  if (key & 0x80) {
    // 唯一能确定 GetAsyncKeyState() 正常工作的时刻，是它告诉我们当前键处于按下
    // 状态。这时按它给的结果更新 g_keyState，以防我们已经和实际不同步。

    for (int i = 0; i < 256; ++i) {
      key = GetAsyncKeyState(i);
      g_keyState[i] = (BYTE)((key < 0) ? 0x80u : 0);
    }
  }

  // 把 g_keyState 复制到 keys。
  for (int i = 0; i < 256; ++i) {
    keys[i] = g_keyState[i];
  }

  key = GetKeyState(VK_CAPITAL);
  keys[VK_CAPITAL] = (BYTE)(((key < 0) ? 0x80 : 0) | (key & 1));
}

static WPARAM makeKeyMsg(UINT virtKey, WCHAR wc, bool noAltGr)
{
  return MAKEWPARAM((WORD)wc, MAKEWORD(virtKey & 0xff, noAltGr ? 1 : 0));
}

static void setDeadKey(WCHAR wc[], int size, UINT flags)
{
  if (g_deadVirtKey != 0) {
    auto virtualKey = static_cast<UINT>(g_deadVirtKey);
    auto scanCode = static_cast<UINT>((g_deadLParam & 0x10ff0000u) >> 16);
    if (ToUnicode(virtualKey, scanCode, g_deadKeyState, wc, size, flags) >= 2) {
      // ToUnicode 返回 >=2 说明我们误删了一个双死键，而不是恢复它。所以用同样
      // 的参数再调一次 ToUnicode，把内部死键状态恢复回来。
      ToUnicode(virtualKey, scanCode, g_deadKeyState, wc, size, flags);

      // 必须记下这件事，因为 g_deadVirtKey 稍后会被清空；不记的话，死键释放时
      // 会错误地恢复死键状态。
      g_deadRelease = g_deadVirtKey;
    }
  }
}

static bool keyboardHookHandler(WPARAM wParam, LPARAM lParam)
{
  DWORD vkCode = static_cast<DWORD>(wParam);
  bool kf_up = (lParam & (KF_UP << 16)) != 0;

  // 检查特殊事件，判断该开始还是停止放行事件、不向服务端上报。这样服务端可以
  // 在本地合成事件，又不会把它们当成用户事件收回来。
  if (wParam == SYNERGY_HOOK_FAKE_INPUT_VIRTUAL_KEY && ((lParam >> 16) & 0xffu) == SYNERGY_HOOK_FAKE_INPUT_SCANCODE) {
    // 更新标志位。
    g_fakeServerInput = ((lParam & 0x80000000u) == 0);
    PostThreadMessage(g_threadID, SYNERGY_MSG_DEBUG, 0xff000000u | wParam, lParam);

    // 丢弃事件。
    return true;
  }

  // 如果等的就是伪造输入，直接放行事件，不转发给服务端。
  if (g_fakeServerInput) {
    PostThreadMessage(g_threadID, SYNERGY_MSG_DEBUG, 0xfe000000u | wParam, lParam);
    return false;
  }

  // VK_RSHIFT 可能带扩展扫描码发来，但右 Shift
  // 不是扩展键，所以把这个位清掉。
  if (wParam == VK_RSHIFT) {
    lParam &= ~0x01000000u;
  }

  // 把事件通知服务端。
  PostThreadMessage(g_threadID, SYNERGY_MSG_DEBUG, wParam, lParam);

  // 忽略死键释放。
  if ((g_deadVirtKey == wParam || g_deadRelease == wParam) && (lParam & 0x80000000u) != 0) {
    g_deadRelease = 0;
    PostThreadMessage(g_threadID, SYNERGY_MSG_DEBUG, wParam | 0x04000000, lParam);
    return false;
  }

  // ToAscii() 需要键盘状态。
  BYTE keys[256];
  keyboardGetState(keys, vkCode, kf_up);

  // ToAscii() 会把 ctrl+字母映射成对应的控制码，把 ctrl+退格映射成删除。这些
  // 转换我们不要，所以清掉 Ctrl 修饰状态。但如果要模拟 AltGr（即 ctrl+alt），
  // 就绝不能清。
  UINT control = keys[VK_CONTROL] | keys[VK_LCONTROL] | keys[VK_RCONTROL];
  UINT menu = keys[VK_MENU] | keys[VK_LMENU] | keys[VK_RMENU];
  if ((control & 0x80) == 0 || (menu & 0x80) == 0) {
    keys[VK_LCONTROL] = 0;
    keys[VK_RCONTROL] = 0;
    keys[VK_CONTROL] = 0;
  } else {
    keys[VK_LCONTROL] = 0x80;
    keys[VK_RCONTROL] = 0x80;
    keys[VK_CONTROL] = 0x80;
    keys[VK_LMENU] = 0x80;
    keys[VK_RMENU] = 0x80;
    keys[VK_MENU] = 0x80;
  }

  // 不知为何 ToAscii() 需要知道是否有菜单处于活动状态。我们不知道，也看不出
  // 有什么办法能查到。那就假定菜单键按下时菜单是打开的。
  // FIXME -- 想个办法判断菜单是否活动。
  UINT flags = 0;
  if ((menu & 0x80) != 0)
    flags |= 1;

  // 在服务端屏幕上，按住 Alt 的小键盘按键原样放行。我们拿不到转换出的字符，
  // 但本机应用能拿到。在客户端屏幕上则照常接管按键；客户端若是 Windows 系统，
  // 会自己合成预期的字符，不是的话多半什么也不做。
  if (g_mode != kHOOK_RELAY_EVENTS) {
    // 不用虚拟键码，因为不知道 NumLock 处于什么状态。改成硬编码扫描码，
    // 希望在各种键盘上都管用。
    UINT sc = (lParam & 0x01ff0000u) >> 16;
    if (menu && (sc >= 0x47u && sc <= 0x52u && sc != 0x4au && sc != 0x4eu)) {
      return false;
    }
  }

  // 把按键事件映射成字符。得先把死键放回去，而这一步的副作用是把它摘掉。
  WCHAR wc[] = {0, 0};
  setDeadKey(wc, 2, flags);

  UINT scanCode = ((lParam & 0x10ff0000u) >> 16);
  int n = ToUnicode((UINT)wParam, scanCode, keys, wc, 2, flags);

  // 映射失败且 Ctrl 和 Alt 都按下时，按两者都未按下再试一次。这处理的是
  // Ctrl 和 Alt 被当作独立修饰键、而非 AltGr 的情况。回给 Synergy 的消息里
  // 会标明这种情形，因为事后没有简单办法推断出来。
  // 如果有死键，得先把它放回去。
  bool noAltGr = false;
  if (n == 0 && (control & 0x80) != 0 && (menu & 0x80) != 0) {
    noAltGr = true;
    PostThreadMessage(g_threadID, SYNERGY_MSG_DEBUG, wParam | 0x05000000, lParam);
    setDeadKey(wc, 2, flags);

    BYTE keys2[256];
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
      keys2[i] = keys[i];
    }
    keys2[VK_LCONTROL] = 0;
    keys2[VK_RCONTROL] = 0;
    keys2[VK_CONTROL] = 0;
    keys2[VK_LMENU] = 0;
    keys2[VK_RMENU] = 0;
    keys2[VK_MENU] = 0;
    n = ToUnicode((UINT)wParam, scanCode, keys2, wc, 2, flags);
  }

  PostThreadMessage(
      g_threadID, SYNERGY_MSG_DEBUG, (wc[0] & 0xffff) | ((wParam & 0xff) << 16) | ((n & 0xf) << 24) | 0x60000000, lParam
  );
  WPARAM charAndVirtKey = 0;
  bool clearDeadKey = false;
  switch (n) {
  default:
    // 该键是死键。

    if (lParam & 0x80000000u)
      // 处理一种罕见情形：某个键既可能当死键，也可能当普通字符，取决于
      // 按了哪些修饰键。这里直接跳出，免得它被当成死键。
      break;

    g_deadVirtKey = wParam;
    g_deadLParam = lParam;
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
      g_deadKeyState[i] = keys[i];
    }
    break;

  case 0:
    // 该键映射不到字符。死键之后按了非字符键时会出现这种情况。
    charAndVirtKey = makeKeyMsg((UINT)wParam, 0, noAltGr);
    break;

  case 1:
    // 该键映射到与死键组合出的字符。
    charAndVirtKey = makeKeyMsg((UINT)wParam, wc[0], noAltGr);
    clearDeadKey = true;
    break;

  case 2: {
    // 上一个死键没有组合成功。给我们的窗口发一对伪造的死键按下/释放。
    WPARAM deadCharAndVirtKey = makeKeyMsg((UINT)g_deadVirtKey, wc[0], noAltGr);
    PostThreadMessage(g_threadID, SYNERGY_MSG_KEY, deadCharAndVirtKey, g_deadLParam & 0x7fffffffu);
    PostThreadMessage(g_threadID, SYNERGY_MSG_KEY, deadCharAndVirtKey, g_deadLParam | 0x80000000u);

    // 使用未组合的字符。
    charAndVirtKey = makeKeyMsg((UINT)wParam, wc[1], noAltGr);
    clearDeadKey = true;
    break;
  }
  }

  // 如果有死键，把它放回去供应用使用。
  if (g_deadVirtKey != 0) {
    ToUnicode((UINT)g_deadVirtKey, (g_deadLParam & 0x10ff0000u) >> 16, g_deadKeyState, wc, 2, flags);
  }

  // 清掉旧的死键状态。
  if (clearDeadKey) {
    g_deadVirtKey = 0;
    g_deadLParam = 0;
  }

  // 把消息转发给我们的窗口。不管是否向客户端转发事件都要这么做，因为这样
  // 才能让本线程的按键状态表保持最新，而查 ScrollLock 的开关状态要靠它。
  // XXX -- 有了动作热键之后，可能只在转发时才需要这么做。
  if (charAndVirtKey != 0) {
    PostThreadMessage(g_threadID, SYNERGY_MSG_DEBUG, charAndVirtKey | 0x07000000, lParam);
    PostThreadMessage(g_threadID, SYNERGY_MSG_KEY, charAndVirtKey, lParam);
  }

  if (g_mode == kHOOK_RELAY_EVENTS) {
    // 放行某些按键。
    switch (wParam) {
    case VK_CAPITAL:
    case VK_NUMLOCK:
    case VK_SCROLL:
      // 放行事件。这些要交给窗口过程，否则键盘指示灯可能不同步。
      break;

    case VK_HANGUL:
      // 用低级钩子时放行这些修饰键，否则丢弃。
      if (g_hookThread == 0) {
        return true;
      }
      break;

    default:
      // discard
      return true;
    }
  }

  return false;
}

#if !NO_GRAB_KEYBOARD
static LRESULT CALLBACK keyboardLLHook(int code, WPARAM wParam, LPARAM lParam)
{
  if (code >= 0) {
    // decode the message
    KBDLLHOOKSTRUCT *info = reinterpret_cast<KBDLLHOOKSTRUCT *>(lParam);

    bool const injected = info->flags & LLKHF_INJECTED;
    if (synergy::windows::shouldIgnoreInjectedInput(g_isPrimary, injected)) {
      return CallNextHookEx(g_keyboardLL, code, wParam, lParam);
    }

    WPARAM vkCode = info->vkCode;
    LPARAM keyData = 1;                // repeat code
    keyData |= (info->scanCode << 16); // scan code
    if (info->flags & LLKHF_EXTENDED) {
      keyData |= (1lu << 24); // extended key
    }
    if (info->flags & LLKHF_ALTDOWN) {
      keyData |= (1lu << 29); // context code
    }
    if (info->flags & LLKHF_UP) {
      keyData |= (1lu << 31); // transition
    }
    // FIXME -- 如果按键原本就是按下状态，应该置上第 30 位，但拿不到这个信息。
    // 因此我们永远不会生成按键重复事件。

    // handle the message
    if (keyboardHookHandler(vkCode, keyData)) {
      return 1;
    }
  }

  return CallNextHookEx(g_keyboardLL, code, wParam, lParam);
}
#endif

//
// 低级鼠标钩子——可以很早地捕获并处理鼠标事件。越早越好。
//

static bool mouseHookHandler(WPARAM wParam, int32_t x, int32_t y, int32_t data)
{
  switch (wParam) {
  case WM_LBUTTONDOWN:
  case WM_MBUTTONDOWN:
  case WM_RBUTTONDOWN:
  case WM_XBUTTONDOWN:
  case WM_LBUTTONDBLCLK:
  case WM_MBUTTONDBLCLK:
  case WM_RBUTTONDBLCLK:
  case WM_XBUTTONDBLCLK:
  case WM_LBUTTONUP:
  case WM_MBUTTONUP:
  case WM_RBUTTONUP:
  case WM_XBUTTONUP:
  case WM_NCLBUTTONDOWN:
  case WM_NCMBUTTONDOWN:
  case WM_NCRBUTTONDOWN:
  case WM_NCXBUTTONDOWN:
  case WM_NCLBUTTONDBLCLK:
  case WM_NCMBUTTONDBLCLK:
  case WM_NCRBUTTONDBLCLK:
  case WM_NCXBUTTONDBLCLK:
  case WM_NCLBUTTONUP:
  case WM_NCMBUTTONUP:
  case WM_NCRBUTTONUP:
  case WM_NCXBUTTONUP:
    // 事件一律转发。如果是在转发，就吃掉它。
    PostThreadMessage(g_threadID, SYNERGY_MSG_MOUSE_BUTTON, wParam, data);
    return (g_mode == kHOOK_RELAY_EVENTS);

  case WM_MOUSEWHEEL:
    if (g_mode == kHOOK_RELAY_EVENTS) {
      // 转发事件。
      PostThreadMessage(g_threadID, SYNERGY_MSG_MOUSE_WHEEL, data, 0);
    }
    return (g_mode == kHOOK_RELAY_EVENTS);

  case WM_MOUSEHWHEEL:
    if (g_mode == kHOOK_RELAY_EVENTS) {
      // 转发事件。
      PostThreadMessage(g_threadID, SYNERGY_MSG_MOUSE_WHEEL, 0, data);
    }
    return (g_mode == kHOOK_RELAY_EVENTS);

  case WM_NCMOUSEMOVE:
  case WM_MOUSEMOVE:
    if (g_mode == kHOOK_RELAY_EVENTS) {
      // 转发并吃掉事件。
      PostThreadMessage(g_threadID, SYNERGY_MSG_MOUSE_MOVE, x, y);
      return true;
    } else if (g_mode == kHOOK_WATCH_JUMP_ZONE) {
      // 低级钩子可能报出屏幕外的假鼠标位置。真够呛。于是我们又会收到反方向的
      // 伪造移动，好把位置拉回屏幕内，这会把双击切换搞得一团糟。服务端会处理
      // 这个。我们把位置钳到屏幕范围内。另外，如果直接丢弃屏幕外位置的事件，
      // 鼠标在边缘附近会显得有点卡。要么接受，要么把这些假事件传下去。我们
      // 先试试传下去。
      bool bogus = false;
      if (x < g_xScreen) {
        x = g_xScreen;
        bogus = true;
      } else if (x >= g_xScreen + g_wScreen) {
        x = g_xScreen + g_wScreen - 1;
        bogus = true;
      }
      if (y < g_yScreen) {
        y = g_yScreen;
        bogus = true;
      } else if (y >= g_yScreen + g_hScreen) {
        y = g_yScreen + g_hScreen - 1;
        bogus = true;
      }

      // 检查鼠标是否在跳转区内。
      bool inside = false;
      using enum DirectionMask;
      if (!inside && (g_zoneSides & static_cast<int>(LeftMask)) != 0) {
        inside = (x < g_xScreen + g_zoneSize);
      }
      if (!inside && (g_zoneSides & static_cast<int>(RightMask)) != 0) {
        inside = (x >= g_xScreen + g_wScreen - g_zoneSize);
      }
      if (!inside && (g_zoneSides & static_cast<int>(TopMask)) != 0) {
        inside = (y < g_yScreen + g_zoneSize);
      }
      if (!inside && (g_zoneSides & static_cast<int>(BottomMask)) != 0) {
        inside = (y >= g_yScreen + g_hScreen - g_zoneSize);
      }

      // relay the event
      PostThreadMessage(g_threadID, SYNERGY_MSG_MOUSE_MOVE, x, y);

      // 在区内且不是假位置，就吃掉事件。
      return inside && !bogus;
    }
  }

  // pass the event
  return false;
}

static LRESULT CALLBACK mouseLLHook(int code, WPARAM wParam, LPARAM lParam)
{
  if (code >= 0) {
    // decode the message
    MSLLHOOKSTRUCT *info = reinterpret_cast<MSLLHOOKSTRUCT *>(lParam);

    bool const injected = info->flags & LLMHF_INJECTED;
    if (synergy::windows::shouldIgnoreInjectedInput(g_isPrimary, injected)) {
      return CallNextHookEx(g_mouseLL, code, wParam, lParam);
    }

    int32_t x = static_cast<int32_t>(info->pt.x);
    int32_t y = static_cast<int32_t>(info->pt.y);
    int32_t w = static_cast<int16_t>(HIWORD(info->mouseData));

    // handle the message
    if (mouseHookHandler(wParam, x, y, w)) {
      return 1;
    }
  }

  return CallNextHookEx(g_mouseLL, code, wParam, lParam);
}

EHookResult MSWindowsHook::install()
{
  assert(g_getMessage == nullptr || g_screenSaver);

  // must be initialized
  if (g_threadID == 0) {
    return kHOOK_FAILED;
  }

  // 丢弃旧的死键。
  g_deadVirtKey = 0;
  g_deadLParam = 0;

  // 重置伪造输入标志。
  g_fakeServerInput = false;

  // 安装低级钩子。要求两个都装成功。
  g_mouseLL = SetWindowsHookEx(WH_MOUSE_LL, &mouseLLHook, nullptr, 0);
#if !NO_GRAB_KEYBOARD
  g_keyboardLL = SetWindowsHookEx(WH_KEYBOARD_LL, &keyboardLLHook, nullptr, 0);
  if (g_mouseLL == nullptr || g_keyboardLL == nullptr) {
    if (g_keyboardLL != nullptr) {
      UnhookWindowsHookEx(g_keyboardLL);
      g_keyboardLL = nullptr;
    }
    if (g_mouseLL != nullptr) {
      UnhookWindowsHookEx(g_mouseLL);
      g_mouseLL = nullptr;
    }
  }
#endif
  // clang-format off
  // 确认想要的钩子都装上了。
  if (
      (g_mouseLL == nullptr) ||
#if !NO_GRAB_KEYBOARD
      (g_keyboardLL == nullptr)
#endif
  ) {
    uninstall();
    return kHOOK_FAILED;
  }
  // clang-format on
  if (g_keyboardLL != nullptr || g_mouseLL != nullptr) {
    g_hookThread = GetCurrentThreadId();
    return kHOOK_OKAY_LL;
  }

  return kHOOK_OKAY;
}

int MSWindowsHook::uninstall()
{
  // 丢弃旧的死键。
  g_deadVirtKey = 0;
  g_deadLParam = 0;

  // uninstall hooks
  if (g_keyboardLL != nullptr) {
    UnhookWindowsHookEx(g_keyboardLL);
    g_keyboardLL = nullptr;
  }
  if (g_mouseLL != nullptr) {
    UnhookWindowsHookEx(g_mouseLL);
    g_mouseLL = nullptr;
  }
  if (g_getMessage != nullptr && !g_screenSaver) {
    UnhookWindowsHookEx(g_getMessage);
    g_getMessage = nullptr;
  }

  return 1;
}

static LRESULT CALLBACK getMessageHook(int code, WPARAM wParam, LPARAM lParam)
{
  if (code >= 0) {
    if (g_screenSaver) {
      MSG *msg = reinterpret_cast<MSG *>(lParam);
      if (msg->message == WM_SYSCOMMAND && msg->wParam == SC_SCREENSAVE) {
        // 广播屏保启动消息。
        PostThreadMessage(g_threadID, SYNERGY_MSG_SCREEN_SAVER, TRUE, 0);
      }
    }
  }

  return CallNextHookEx(g_getMessage, code, wParam, lParam);
}

int MSWindowsHook::installScreenSaver()
{
  // must be initialized
  if (g_threadID == 0) {
    return 0;
  }

  // 生成屏保消息。
  g_screenSaver = true;

  // 未安装时才安装钩子。
  if (g_getMessage == nullptr) {
    g_getMessage = SetWindowsHookEx(WH_GETMESSAGE, &getMessageHook, nullptr, 0);
  }

  return (g_getMessage != nullptr) ? 1 : 0;
}

int MSWindowsHook::uninstallScreenSaver()
{
  // 除非还装着滚轮钩子，否则卸载钩子。
  if (g_getMessage != nullptr) {
    UnhookWindowsHookEx(g_getMessage);
    g_getMessage = nullptr;
  }

  // 屏保钩子已卸载。
  g_screenSaver = false;

  return 1;
}
