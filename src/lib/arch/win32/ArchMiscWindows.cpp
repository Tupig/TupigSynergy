/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-FileCopyrightText: (C) 2012 - 2016, 2024 - 2025 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "arch/win32/ArchMiscWindows.h"

#include "arch/win32/XArchWindows.h"
#include "base/Log.h"
#include "base/String.h"
#include "common/Constants.h"

#include <Psapi.h>
#include <sddl.h>

#include <array>
#include <filesystem>
#include <limits>
#include <stdexcept>

// 调试日志系统初始化之前的 Windows 引导代码时有用。
// 挂上微软调试器或用 DebugView 程序就能看到这些输出。
#define MS_LOG_DEBUG(message, ...)                                                                                     \
  OutputDebugStringA((synergy::string::sprintf((s_binaryName + ": " + message + "\n").c_str(), __VA_ARGS__)).c_str())

//
// 自由函数
//

void errorMessageBox(const char *message, const char *title = "Fatal Error");

std::string getBinaryName()
{
  std::array<char, MAX_PATH> buffer;
  if (!GetModuleFileNameA(nullptr, buffer.data(), MAX_PATH)) {
    errorMessageBox("Failed to get binary name.");
    abort();
  }

  return std::filesystem::path(buffer.data()).filename().string();
}

void errorMessageBox(const char *message, const char *title)
{
  MessageBoxA(nullptr, message, title, MB_ICONERROR | MB_OK);
}

// 引导日志用它区分守护服务和客户端/服务端的消息。
const std::string s_binaryName = getBinaryName();

//
// ArchMiscWindows
//

DWORD ArchMiscWindows::s_busyState = 0;
ArchMiscWindows::STES_t ArchMiscWindows::s_stes = nullptr;
HICON ArchMiscWindows::s_largeIcon = nullptr;
HICON ArchMiscWindows::s_smallIcon = nullptr;
HINSTANCE ArchMiscWindows::s_instanceWin32 = nullptr;

void ArchMiscWindows::init()
{
  // 别让 Windows 的系统错误弹窗冒出来。
  SetErrorMode(SEM_FAILCRITICALERRORS);
}

HANDLE ArchMiscWindows::createProtectedGlobalEvent(
    const std::wstring &name, BOOL manualReset, BOOL initialState, const wchar_t *sddl
)
{
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &descriptor, nullptr)) {
    return nullptr;
  }

  SECURITY_ATTRIBUTES attributes{};
  attributes.nLength = sizeof(attributes);
  attributes.lpSecurityDescriptor = descriptor;
  attributes.bInheritHandle = FALSE;

  const HANDLE event = CreateEventW(&attributes, manualReset, initialState, name.c_str());
  const auto error = GetLastError();
  LocalFree(descriptor);

  if (event == nullptr) {
    return nullptr;
  }

  // 同名对象已经存在：可能是低权限进程抢先建的，那这个句柄就指向了
  // 攻击者控制的对象。拒收它，让调用方重试或明着失败。
  if (error == ERROR_ALREADY_EXISTS) {
    CloseHandle(event);
    SetLastError(ERROR_ALREADY_EXISTS);
    return nullptr;
  }

  return event;
}

HKEY ArchMiscWindows::openKey(HKEY key, const TCHAR *keyName)
{
  return openKey(key, keyName, false);
}

HKEY ArchMiscWindows::openKey(HKEY key, const TCHAR *const *keyNames)
{
  return openKey(key, keyNames, false);
}

HKEY ArchMiscWindows::addKey(HKEY key, const TCHAR *keyName)
{
  return openKey(key, keyName, true);
}

HKEY ArchMiscWindows::addKey(HKEY key, const TCHAR *const *keyNames)
{
  return openKey(key, keyNames, true);
}

HKEY ArchMiscWindows::openKey(HKEY key, const TCHAR *keyName, bool create)
{
  // 父键是 nullptr 就忽略
  if (key == nullptr) {
    return nullptr;
  }

  // 打开下一个键
  HKEY newKey;
  LSTATUS result = RegOpenKeyEx(key, keyName, 0, KEY_WRITE | KEY_QUERY_VALUE, &newKey);
  if (result != ERROR_SUCCESS && create) {
    DWORD disp;
    result = RegCreateKeyEx(key, keyName, 0, nullptr, 0, KEY_WRITE | KEY_QUERY_VALUE, nullptr, &newKey, &disp);
  }
  if (result != ERROR_SUCCESS) {
    RegCloseKey(key);
    return nullptr;
  }

  // 切到新键
  RegCloseKey(key);
  return newKey;
}

HKEY ArchMiscWindows::openKey(HKEY key, const TCHAR *const *keyNames, bool create)
{
  for (size_t i = 0; key != nullptr && keyNames[i] != nullptr; ++i) {
    // 打开下一个键
    key = openKey(key, keyNames[i], create);
  }
  return key;
}

void ArchMiscWindows::closeKey(HKEY key)
{
  assert(key != nullptr);
  if (key == nullptr)
    return;
  RegCloseKey(key);
}

void ArchMiscWindows::deleteKey(HKEY key, const TCHAR *name)
{
  assert(key != nullptr);
  assert(name != nullptr);
  if (key == nullptr || name == nullptr)
    return;
  RegDeleteKey(key, name);
}

ArchMiscWindows::EValueType ArchMiscWindows::typeOfValue(HKEY key, const TCHAR *name)
{
  DWORD type;
  LONG result = RegQueryValueEx(key, name, 0, &type, nullptr, nullptr);
  if (result != ERROR_SUCCESS) {
    return kNO_VALUE;
  }
  switch (type) {
  case REG_DWORD:
    return kUINT;

  case REG_SZ:
    return kSTRING;

  case REG_BINARY:
    return kBINARY;

  default:
    return kUNKNOWN;
  }
}

void ArchMiscWindows::setValue(HKEY key, const TCHAR *name, const std::string &value)
{
  if (key == nullptr) {
    throw std::invalid_argument("Registry key cannot be nullptr");
  }
  // REG_SZ 在 Windows 上是宽字符：直接写窄字节的话，readValueString 按宽字符
  // 读出来是乱码，每个字节和它后面的零被当成一对字符。这里先转成宽字符再写。
  if (value.size() > static_cast<size_t>((std::numeric_limits<int>::max)())) {
    throw std::length_error("Registry string is too long");
  }
  std::wstring wide;
  if (!value.empty()) {
    const int wideLength = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), nullptr, 0);
    if (wideLength <= 0) {
      return;
    }
    wide.resize(static_cast<size_t>(wideLength));
    if (MultiByteToWideChar(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), wide.data(), wideLength) !=
        wideLength) {
      return;
    }
  }
  if (wide.size() >= static_cast<size_t>((std::numeric_limits<DWORD>::max)()) / sizeof(wchar_t)) {
    throw std::length_error("Registry string is too long");
  }
  RegSetValueExW(
      key, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(wide.c_str()),
      static_cast<DWORD>((wide.size() + 1) * sizeof(wchar_t))
  );
}

void ArchMiscWindows::setValue(HKEY key, const TCHAR *name, DWORD value)
{
  if (key == nullptr) {
    throw std::invalid_argument("Registry key cannot be nullptr");
  }
  RegSetValueEx(key, name, 0, REG_DWORD, reinterpret_cast<CONST BYTE *>(&value), sizeof(DWORD));
}

std::wstring ArchMiscWindows::readBinaryOrString(HKEY key, const TCHAR *name, DWORD type)
{
  // 取字符串长度
  DWORD actualType;
  DWORD size = 0;
  LONG result = RegQueryValueEx(key, name, 0, &actualType, nullptr, &size);
  if (result != ERROR_SUCCESS || actualType != type) {
    return std::wstring();
  }

  // 长度为零就返回空串
  if (size == 0 || (type == REG_SZ && size % sizeof(wchar_t) != 0)) {
    return std::wstring();
  }

  // RegQueryValueEx 给的 size 是字节数。REG_SZ 存的是宽字符，字符数要除以
  // 宽字符的字节数；直接拿字节数当字符数，读出来会多出一截乱码。
  const bool wide = (type == REG_SZ);
  const size_t count = wide ? static_cast<size_t>(size) / sizeof(wchar_t) : static_cast<size_t>(size);

  // 分配空间
  wchar_t *buffer = new wchar_t[count];

  // 读值
  DWORD read = static_cast<DWORD>(count * sizeof(wchar_t));
  result = RegQueryValueEx(key, name, 0, &actualType, reinterpret_cast<BYTE *>(buffer), &read);
  if (result != ERROR_SUCCESS || actualType != type || (wide && read % sizeof(wchar_t) != 0)) {
    delete[] buffer;
    return std::wstring();
  }

  // 清理并返回值
  size_t length = wide ? static_cast<size_t>(read) / sizeof(wchar_t) : static_cast<size_t>(read);
  if (wide && length > 0 && buffer[length - 1] == L'\0') {
    // 别把结尾的 nul 算进去；std::wstring 自己会补一个。
    --length;
  }
  std::wstring value(buffer, length);
  delete[] buffer;
  return value;
}

std::wstring ArchMiscWindows::readValueString(HKEY key, const TCHAR *name)
{
  return readBinaryOrString(key, name, REG_SZ);
}

DWORD
ArchMiscWindows::readValueInt(HKEY key, const TCHAR *name)
{
  DWORD type;
  DWORD value;
  DWORD size = sizeof(value);
  LONG result = RegQueryValueEx(key, name, 0, &type, reinterpret_cast<BYTE *>(&value), &size);
  if (result != ERROR_SUCCESS || type != REG_DWORD) {
    return 0;
  }
  return value;
}

void ArchMiscWindows::addBusyState(DWORD busyModes)
{
  s_busyState |= busyModes;
  setThreadExecutionState(s_busyState);
}

void ArchMiscWindows::removeBusyState(DWORD busyModes)
{
  s_busyState &= ~busyModes;
  setThreadExecutionState(s_busyState);
}

void ArchMiscWindows::setThreadExecutionState(DWORD busyModes)
{
  // 动态查找函数，老系统上也能跑
  if (s_stes == nullptr) {
    HINSTANCE kernel = LoadLibrary(L"kernel32.dll");
    if (kernel != nullptr) {
      s_stes = reinterpret_cast<STES_t>(GetProcAddress(kernel, "SetThreadExecutionState"));
    }
    if (s_stes == nullptr) {
      s_stes = &ArchMiscWindows::dummySetThreadExecutionState;
    }
  }

  // 转成 STES 需要的形式
  DWORD state = 0;
  if ((busyModes & kSYSTEM) != 0) {
    state |= ES_SYSTEM_REQUIRED;
  }
  if ((busyModes & kDISPLAY) != 0) {
    state |= ES_DISPLAY_REQUIRED;
  }
  if (state != 0) {
    state |= ES_CONTINUOUS;
  }

  // 干活
  s_stes(state);
}

DWORD
ArchMiscWindows::dummySetThreadExecutionState(DWORD)
{
  // 什么都不做
  return 0;
}

void ArchMiscWindows::wakeupDisplay()
{
  // 这里不能用 ::setThreadExecutionState，它会带上 ES_CONTINUOUS，
  // 我们不想要那个。

  if (s_stes == nullptr) {
    HINSTANCE kernel = LoadLibrary(L"kernel32.dll");
    if (kernel != nullptr) {
      s_stes = reinterpret_cast<STES_t>(GetProcAddress(kernel, "SetThreadExecutionState"));
    }
    if (s_stes == nullptr) {
      s_stes = &ArchMiscWindows::dummySetThreadExecutionState;
    }
  }

  s_stes(ES_DISPLAY_REQUIRED);

  // 恢复原来的执行状态
  setThreadExecutionState(s_busyState);
}

bool ArchMiscWindows::wasLaunchedAsService()
{
  std::wstring name;
  if (!getParentProcessName(name)) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "cannot determine if process was launched as service"));
    return false;
  }

  return (name == L"services.exe");
}

bool ArchMiscWindows::getParentProcessName(std::wstring &name)
{
  PROCESSENTRY32 parentEntry;
  if (!getParentProcessEntry(parentEntry)) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not get entry for parent process"));
    return false;
  }

  name = parentEntry.szExeFile;
  return true;
}

BOOL WINAPI ArchMiscWindows::getSelfProcessEntry(PROCESSENTRY32 &entry)
{
  // 用当前 PID 拿进程条目
  return getProcessEntry(entry, GetCurrentProcessId());
}

BOOL WINAPI ArchMiscWindows::getParentProcessEntry(PROCESSENTRY32 &entry)
{
  // 先拿当前进程，才能知道父进程 PID
  PROCESSENTRY32 selfEntry;
  if (!getSelfProcessEntry(selfEntry)) {
    return FALSE;
  }

  // 用父进程 PID 拿进程条目
  return getProcessEntry(entry, selfEntry.th32ParentProcessID);
}

BOOL WINAPI ArchMiscWindows::getProcessEntry(PROCESSENTRY32 &entry, DWORD processID)
{
  // 先给正在跑的进程拍个快照
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) {
    LOG_ERR("could not get process snapshot (error: %i)", GetLastError());
    return FALSE;
  }

  entry.dwSize = sizeof(PROCESSENTRY32);

  // 拿第一个进程；这都拿不到的话，
  // 后面基本也没戏了
  BOOL gotEntry = Process32First(snapshot, &entry);
  if (!gotEntry) {
    LOG_ERR("could not get first process entry (error: %i)", GetLastError());
    CloseHandle(snapshot);
    return FALSE;
  }

  BOOL found = FALSE;
  while (gotEntry) {

    if (entry.th32ProcessID == processID) {
      // 找到当前进程了
      found = TRUE;
      break;
    }

    // 看下一个条目（到头循环就停）
    gotEntry = Process32Next(snapshot, &entry);
  }

  CloseHandle(snapshot);
  return found;
}

HINSTANCE
ArchMiscWindows::instanceWin32()
{
  assert(s_instanceWin32 != nullptr);
  return s_instanceWin32;
}

void ArchMiscWindows::setInstanceWin32(HINSTANCE instance)
{
  assert(instance != nullptr);
  s_instanceWin32 = instance;
}

std::wstring ArchMiscWindows::getActiveDesktopName()
{
  HDESK desk = OpenInputDesktop(0, TRUE, GENERIC_READ);
  if (desk == nullptr) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not open input desktop"));
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  DWORD size;
  GetUserObjectInformation(desk, UOI_NAME, nullptr, 0, &size);
  auto *name = (TCHAR *)alloca(size + sizeof(TCHAR));
  GetUserObjectInformation(desk, UOI_NAME, name, size, &size);
  CloseDesktop(desk);
  return name;
}

HMODULE ArchMiscWindows::findLoadedModule(std::array<const char *, 2> moduleNames)
{
  std::array<HMODULE, 1024> hModules;
  DWORD cbNeeded;

  HANDLE hProcess = GetCurrentProcess();
  if (!EnumProcessModules(hProcess, hModules.data(), sizeof(hModules), &cbNeeded)) {
    errorMessageBox("Failed to enumerate process modules.");
    abort();
  }

  std::array<char, MAX_PATH> loadedModuleName;
  for (size_t i = 0; i < (cbNeeded / sizeof(HMODULE)); ++i) {
    if (!GetModuleBaseNameA(
            hProcess, hModules[i], loadedModuleName.data(), static_cast<DWORD>(loadedModuleName.size())
        )) {
      LOG_WARN("could not get base name of loaded module %d", i);
      continue;
    }

    for (const auto &moduleName : moduleNames) {
      if (_stricmp((loadedModuleName.data()), moduleName) == 0) {
        return hModules[i];
      }
    }
  }

  return nullptr;
}

// 强制要求 MSVC 运行库的最低版本看着挺严，但我们有充分的理由。
//
// 微软允许程序用的运行库 DLL 比编译它时用的旧。理由是：大版本相同的时候
// 运行库 DLL 号称 ABI 兼容，比如 MSVC 运行库 14.0 号称兼容 14.42。
// 但我们踩到过一些很刁钻的坑，比如锁互斥量直接访问违例。
//
// 微软如何在运行库小版本之间打破 ABI 兼容的例子：
// https://stackoverflow.com/questions/69990339/why-is-stdmutex-so-much-worse-than-stdshared-mutex-in-visual-c
//
// 我们的 CI 用最新编译器构建，所以这种情况下至少得要求跟编译器
// 同期发布的运行库 DLL。
//
// 为了照顾开发者，我们允许用旧一点的编译器构建，比如我们支持的
// Qt 版本所要求的最低编译器。
void ArchMiscWindows::guardRuntimeVersion() // NOSONAR - `noreturn` is not available
{
  // 下面这道检查验的是*已安装*的 MSVC 运行库 DLL，因为微软允许程序
  // 配着比编译时更旧、名义上 ABI 兼容的运行库 DLL 跑，而这真出过 ABI
  // bug（见上面的注释）。这个前提只对动态链接的 CRT（/MD）成立：
  // 静态链接的 CRT（/MT，vcpkg 静态三元组用的就是它）把运行库直接
  // 烧进了本二进制，永远和编译器匹配，不存在需要查找或检查版本的
  // 可再发行组件。MSVC 只在 /MD 和 /MDd 时才定义 _DLL。
#if !defined(_DLL)
  MS_LOG_DEBUG("static C runtime in use, skipping MSVC runtime version guard");
  return;
#else
  auto hModule = findLoadedModule({"vcruntime140.dll", "vcruntime140d.dll"});
  if (hModule == nullptr) {
    errorMessageBox("Failed to find MSVC runtime DLL.");
    abort();
  }

  MS_LOG_DEBUG("found msvc runtime dll, handle: %p", hModule);

  std::array<char, MAX_PATH> pathBuffer;
  const auto path = pathBuffer.data();
  if (!GetModuleFileNameA(hModule, path, MAX_PATH)) {
    errorMessageBox("Failed to get path of MSVC runtime.");
    abort();
  }

  MS_LOG_DEBUG("msvc runtime dll path: %s", path);

  DWORD handle;
  DWORD size = GetFileVersionInfoSizeA(path, &handle);
  if (size <= 0) {
    errorMessageBox("Failed to get version info size for MSVC runtime.");
    abort();
  }

  MS_LOG_DEBUG("msvc runtime dll version info size: %d", size);

  std::vector<BYTE> versionInfo(size);
  if (!GetFileVersionInfoA(path, handle, size, versionInfo.data())) {
    errorMessageBox("Failed to get file version info for MSVC runtime.");
    abort();
  }

  MS_LOG_DEBUG("msvc runtime dll version info ok, querying values");

  VS_FIXEDFILEINFO *fileInfo = nullptr;
  const auto lplpFileInfo = reinterpret_cast<void **>(&fileInfo); // NOSONAR - Idiomatic Win32
  if (UINT len = 0; !VerQueryValueA(versionInfo.data(), "\\", lplpFileInfo, &len)) {
    errorMessageBox("Failed to query file version info for MSVC runtime.");
    abort();
  }

  const auto currentMajor = HIWORD(fileInfo->dwFileVersionMS);
  const auto currentMinor = LOWORD(fileInfo->dwFileVersionMS);
  const auto currentBuild = HIWORD(fileInfo->dwFileVersionLS);

  MS_LOG_DEBUG("msvc runtime dll version: %d.%d.%d", currentMajor, currentMinor, currentBuild);

  if (currentMajor < kWindowsRuntimeMajor || currentMinor < kWindowsRuntimeMinor) {
    const auto message = synergy::string::sprintf(
        "Installed Microsoft Visual C++ Runtime v%d.%d.%d is outdated.\n\n"
        "Minimum required version: v%d.%d\n\n"
        "Please update to the latest Microsoft Visual C++ Redistributable.",
        currentMajor, currentMinor, currentBuild, kWindowsRuntimeMajor, kWindowsRuntimeMinor
    );
    MessageBoxA(nullptr, message.c_str(), "Dependency Error", MB_ICONERROR | MB_OK);
    exit(1);
  }
#endif
}

bool ArchMiscWindows::isProcessElevated()
{
  LOG_DEBUG("checking if process is elevated");

  HANDLE hToken = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  TOKEN_ELEVATION elevation;
  DWORD dwSize = sizeof(TOKEN_ELEVATION);
  const auto infoOk = GetTokenInformation(hToken, TokenElevation, &elevation, sizeof(elevation), &dwSize);
  // 先取错误再 CloseHandle——CloseHandle 会覆盖 last-error 槽位
  const auto err = infoOk ? ERROR_SUCCESS : GetLastError();
  CloseHandle(hToken);
  if (!infoOk) {
    throw std::runtime_error(windowsErrorToString(err));
  }

  const auto isElevated = elevation.TokenIsElevated;
  LOG_DEBUG("process is %s", isElevated ? "elevated" : "not elevated");
  return isElevated;
}
