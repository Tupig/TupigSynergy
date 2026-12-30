/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2025 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsWatchdog.h"
#include "MSWindowsPolicies.h"

#include "App.h"
#include "MSWindowsHandle.h"
#include "arch/Arch.h"
#include "arch/win32/ArchMiscWindows.h"
#include "arch/win32/XArchWindows.h"
#include "base/Log.h"
#include "base/LogOutputters.h"
#include "base/TMethodJob.h"
#include "common/Constants.h"
#include "common/LogLevel.h"

#include <Shellapi.h>
#include <UserEnv.h>

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <shlobj.h>
#include <tchar.h>

#include <QByteArray>
#include <QString>
#include <QStringDecoder>

#include <algorithm>
#include <cstdint>
#include <vector>

//
// 自由函数
//

using NtQueryInformationProcess = LONG(NTAPI *)(HANDLE, ULONG, PVOID, ULONG, PULONG);

struct NtUnicodeString
{
  USHORT length;
  USHORT maximumLength;
  PWSTR buffer;
};

bool isCoreProcess(HANDLE process)
{
  const auto query = reinterpret_cast<NtQueryInformationProcess>(
      GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess")
  );
  if (query == nullptr) {
    return false;
  }

  constexpr ULONG kProcessCommandLineInformation = 60;
  ULONG bytes = 0;
  query(process, kProcessCommandLineInformation, nullptr, 0, &bytes);
  if (bytes < sizeof(NtUnicodeString)) {
    return false;
  }

  std::vector<wchar_t> storage((bytes + sizeof(wchar_t) - 1) / sizeof(wchar_t));
  if (query(process, kProcessCommandLineInformation, storage.data(), bytes, &bytes) < 0) {
    return false;
  }

  const auto *command = reinterpret_cast<const NtUnicodeString *>(storage.data());
  const auto begin = reinterpret_cast<std::uintptr_t>(storage.data());
  const auto end = begin + storage.size() * sizeof(wchar_t);
  const auto commandBegin = reinterpret_cast<std::uintptr_t>(command->buffer);
  const auto commandEnd = commandBegin + command->length;
  if (command->buffer == nullptr || command->length == 0 || commandBegin < begin || commandEnd > end ||
      command->length % sizeof(wchar_t) != 0) {
    return false;
  }

  const std::wstring commandLine(command->buffer, command->length / sizeof(wchar_t));
  int count = 0;
  auto *arguments = CommandLineToArgvW(commandLine.c_str(), &count);
  if (arguments == nullptr) {
    return false;
  }
  bool core = false;
  for (int index = 1; index < count; ++index) {
    if (_wcsicmp(arguments[index], kWindowsCoreArgumentW) == 0) {
      core = true;
      break;
    }
  }
  LocalFree(arguments);
  return core;
}

HANDLE openProcessForKill(const PROCESSENTRY32 &entry)
{
  // pid 0 是「系统空闲进程」
  if (entry.th32ProcessID == 0)
    return nullptr;

  if (_wcsicmp(entry.szExeFile, kWindowsAppBinNameW) != 0) {
    return nullptr;
  }

  const DWORD desiredAccess = PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE;
  HANDLE handle = OpenProcess(desiredAccess, FALSE, entry.th32ProcessID);
  if (handle == nullptr) {
    LOG_WARN(
        "could not open process handle for kill, pid=%u, error=%s", entry.th32ProcessID,
        windowsErrorToString(GetLastError()).c_str()
    );
    return nullptr;
  }

  // GUI、服务和核心共用一个可执行文件。只有明确带 --core 启动的进程
  // 才是看门狗可以关掉的孤儿。
  if (entry.th32ProcessID == GetCurrentProcessId() || !isCoreProcess(handle)) {
    CloseHandle(handle);
    return nullptr;
  }

  return handle;
}

//
// MSWindowsWatchdog
//

MSWindowsWatchdog::MSWindowsWatchdog(bool foreground, FileLogOutputter &fileLogOutputter)
    : m_fileLogOutputter(fileLogOutputter),
      m_foreground(foreground)
{
  initSasFunc();
  initOutputReadPipe();
}

MSWindowsWatchdog::~MSWindowsWatchdog()
{
  stop();

  // 读线程已汇合；把它用着的管道句柄关掉
  if (m_outputReadPipe != nullptr) {
    CloseHandle(m_outputReadPipe);
    m_outputReadPipe = nullptr;
  }
  if (m_outputWritePipe != nullptr) {
    CloseHandle(m_outputWritePipe);
    m_outputWritePipe = nullptr;
  }
}

void MSWindowsWatchdog::startAsync()
{
  m_mainThread = std::make_unique<Thread>(new TMethodJob(this, &MSWindowsWatchdog::mainLoop, nullptr));
  m_outputThread = std::make_unique<Thread>(new TMethodJob(this, &MSWindowsWatchdog::outputLoop, nullptr));
  m_sasThread = std::make_unique<Thread>(new TMethodJob(this, &MSWindowsWatchdog::sasLoop, nullptr));
}

void MSWindowsWatchdog::stop()
{
  static constexpr double kThreadWaitSeconds = 5;

  m_running = false;

  if (m_mainThread != nullptr && !m_mainThread->wait(kThreadWaitSeconds)) {
    LOG_WARN(QT_TRANSLATE_NOOP("EngineLogMessages", "main thread is slow to stop, waiting"));
    m_mainThread->wait();
  }
  if (m_outputThread != nullptr && !m_outputThread->wait(kThreadWaitSeconds)) {
    LOG_WARN(QT_TRANSLATE_NOOP("EngineLogMessages", "output thread is slow to stop, waiting"));
    m_outputThread->wait();
  }
  if (m_sasThread != nullptr && !m_sasThread->wait(kThreadWaitSeconds)) {
    LOG_WARN(QT_TRANSLATE_NOOP("EngineLogMessages", "sas thread is slow to stop, waiting"));
    m_sasThread->wait();
  }
}

HANDLE
MSWindowsWatchdog::duplicateProcessToken(HANDLE process, LPSECURITY_ATTRIBUTES security)
{
  HANDLE sourceToken;

  BOOL tokenRet = OpenProcessToken(process, TOKEN_ASSIGN_PRIMARY | TOKEN_ALL_ACCESS, &sourceToken);

  if (!tokenRet) {
    LOG_ERR("could not open token, process handle: %d", process);
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  LOG_DEBUG("got token %i, duplicating", sourceToken);

  HANDLE newToken;
  BOOL duplicateRet = DuplicateTokenEx(
      sourceToken, TOKEN_ASSIGN_PRIMARY | TOKEN_ALL_ACCESS, security, SecurityImpersonation, TokenPrimary, &newToken
  );

  if (!duplicateRet) {
    CloseHandle(sourceToken);
    LOG_ERR("could not duplicate token %i", sourceToken);
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  CloseHandle(sourceToken);
  LOG_DEBUG("duplicated, new token: %i", newToken);
  return newToken;
}

HANDLE
MSWindowsWatchdog::getUserToken(LPSECURITY_ATTRIBUTES security, bool elevatedToken)
{
  m_session.updateActiveSession();

  if (elevatedToken) {

    LOG_DEBUG("getting elevated token");

    HANDLE process;
    if (!m_session.isProcessInSession(L"winlogon.exe", &process)) {
      throw std::runtime_error("cannot get user token without winlogon.exe");
    }
    if (process == nullptr) {
      throw std::runtime_error("found winlogon.exe but failed to open process handle");
    }

    try {
      HANDLE token = duplicateProcessToken(process, security);
      if (process != nullptr) {
        CloseHandle(process);
      }
      return token;
    } catch (...) {
      LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "failed to duplicate user token from winlogon.exe"));
      if (process != nullptr) {
        CloseHandle(process);
      }
      throw;
    }
  } else {
    LOG_DEBUG("getting non-elevated token");
    return m_session.getUserToken(security);
  }
}

void MSWindowsWatchdog::mainLoop(const void *)
{
  using enum ProcessState;

  // 快照/枚举失败时这里会抛异常；让异常逃出线程入口的话，
  // std::terminate 会把整个守护服务干掉
  try {
    shutdownExistingProcesses();
  } catch (std::exception &e) {
    LOG_ERR("could not shut down existing processes: %s", e.what());
  } catch (...) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not shut down existing processes"));
  }

  LOG_DEBUG("starting watchdog main loop");
  while (m_running) {
    LOG_VERBOSE("locking process state mutex in watchdog main loop");
    std::unique_lock lock(m_processStateMutex);

    if (m_processState == Running && !m_command.empty() && !m_foreground && m_session.hasChanged()) {
      LOG_DEBUG("session changed, queueing process start");
      m_processState = StartPending;
      m_nextStartTime.reset();
    }

    switch (m_processState) {
    case Idle:
      LOG_VERBOSE("watchdog process state idle");
      break;

    case StartScheduled: {
      LOG_VERBOSE("watchdog process start scheduled");
      if (m_nextStartTime.has_value() && m_nextStartTime.value() <= Arch::time()) {
        LOG_DEBUG("start time reached, queueing process start");
        m_processState = StartPending;
      }
    } break;

    case StartPending: {
      LOG_DEBUG("watchdog starting new process");
      const auto generation = m_configGeneration;
      try {
        startProcess();
      } catch (std::exception &e) { // NOSONAR - Catching all exceptions
        m_processState = handleStartError(e.what());
        break;
      } catch (...) { // NOSONAR - Catching remaining exceptions
        m_processState = handleStartError();
        break;
      }

      // CreateProcess 已经返回。先释放互斥量再等它稳定，
      // 免得停止请求或新命令被这次 sleep 卡在后面。
      LOG_VERBOSE("unlocking process state mutex while the new process settles");
      lock.unlock();
      Arch::sleep(1);
      lock.lock();

      if (generation != m_configGeneration || m_processState != StartPending) {
        LOG_DEBUG("watchdog config changed while the new process was settling");
        break;
      }

      if (!isProcessRunning()) {
        m_process.reset();
        m_processState = handleStartError("process immediately stopped");
        break;
      }

      m_lastStartTime = Arch::time();
      m_processState = Running;
      LOG_DEBUG("started core process from watchdog");
    } break;

    case Running: {
      LOG_VERBOSE("watchdog process in running state");
      if (!isProcessRunning()) {
        LOG_WARN("detected application not running, pid=%d", m_process->info().dwProcessId);
        // 活了一阵子的进程算健康启动；秒挂的崩溃会持续累积失败次数，
        // 让重试间隔越拉越长
        if (synergy::windows::hasStableUptime(Arch::time() - m_lastStartTime)) {
          m_startFailures = 0;
        }
        m_processState = handleStartError("process stopped unexpectedly");
      }
    } break;

    case StopPending: {
      LOG_DEBUG("watchdog stopping current process");
      if (m_process != nullptr) {
        m_process->shutdown();
        m_process.reset();
      } else {
        LOG_WARN(QT_TRANSLATE_NOOP("EngineLogMessages", "no process to stop"));
      }
      shutdownExistingProcesses();
      m_processState = Idle;
    } break;
    }

    LOG_VERBOSE("unlocking process state mutex in watchdog main loop");
    lock.unlock();

    // 只睡 100 毫秒而不是 1 秒，服务关起来能快一些。
    LOG_VERBOSE("watchdog main loop sleeping");
    Arch::sleep(0.1);
  }

  LOG_DEBUG("watchdog main loop finished");

  if (m_process != nullptr) {
    LOG_DEBUG("terminating running process on exit");
    m_process->shutdown();
    m_process.reset();
  }

  shutdownExistingProcesses();
}

bool MSWindowsWatchdog::isProcessRunning()
{
  if (m_process == nullptr) {
    return false;
  }

  DWORD exitCode = 0;
  if (!GetExitCodeProcess(m_process->info().hProcess, &exitCode)) {
    LOG_WARN(
        QT_TRANSLATE_NOOP("EngineLogMessages", "could not query process exit code, treating process as not running")
    );
    return false;
  }
  return exitCode == STILL_ACTIVE;
}

void MSWindowsWatchdog::startProcess()
{
  if (m_command.empty()) {
    throw std::runtime_error("cannot start process, command is empty");
  }

  if (m_process != nullptr) {
    LOG_DEBUG("closing existing process to make way for new one");
    m_process->shutdown();
    m_process.reset();
  }

  m_process = std::make_unique<synergy::platform::MSWindowsProcess>(m_command, m_outputWritePipe, m_outputWritePipe);

  LOG_INFO("running command (%s): %ls", m_elevateProcess ? "elevated" : "not elevated", m_command.c_str());

  BOOL createRet;
  if (m_foreground) {
    LOG_DEBUG("starting command in foreground");
    createRet = m_process->startInForeground();
  } else {
    LOG_DEBUG("starting new process in user session");

    SECURITY_ATTRIBUTES sa;
    ZeroMemory(&sa, sizeof(SECURITY_ATTRIBUTES));
    HANDLE userToken = getUserToken(&sa, m_elevateProcess);

    // 设 UIAccess，修 Windows 8 上的 GUI 交互
    DWORD uiAccess = 1;
    SetTokenInformation(userToken, TokenUIAccess, &uiAccess, sizeof(DWORD));

    createRet = m_process->startAsUser(userToken, &sa);
  }

  if (!createRet) {
    const auto error = GetLastError();
    m_process.reset();
    LOG_ERR("daemon failed to run command, error: %s", windowsErrorToString(error).c_str());
    throw std::runtime_error(windowsErrorToString(error));
  }

  LOG_VERBOSE(
      "process info, session=%i, elevated=%s, command: %ls", m_session.getActiveSessionId(),
      m_elevateProcess ? "yes" : "no", m_command.c_str()
  );
}

void MSWindowsWatchdog::setStartFailureCallback(StartFailureCallback callback)
{
  std::scoped_lock lock{m_processStateMutex};
  m_startFailureCallback = std::move(callback);
}

void MSWindowsWatchdog::setProcessConfig(const std::string_view &command, bool elevate)
{
  LOG_VERBOSE("locking process state mutex for watchdog config change");
  std::scoped_lock lock{m_processStateMutex};

  LOG_DEBUG("setting watchdog process config");
  ++m_configGeneration;
  const auto bytes = QByteArray(command.data(), static_cast<qsizetype>(command.size()));
  m_command = QString::fromUtf8(bytes).toStdWString();
  m_elevateProcess = elevate;

  if (m_command.empty()) {
    LOG_DEBUG("command cleared, queueing process stop");
    m_processState = ProcessState::StopPending;
  } else {
    LOG_DEBUG("command changed, queueing process start");
    m_processState = ProcessState::StartPending;
    m_nextStartTime.reset();
  }
}

void MSWindowsWatchdog::outputLoop(const void *)
{
  static constexpr DWORD kBufSize = 4096;

  BYTE raw[kBufSize];
  DWORD bytesRead = 0;

  // 警告：只要启动进程、读输出还在用 Win32 API，这里就得手动解码。
  // 用字节解码器可以避免一个读块里出现半个 UTF-8 序列时输出乱码。
  // 将来换到 Qt 进程 API 之后，这一坨都能简化掉。
  QStringDecoder decoder(QStringDecoder::Utf8);

  // 把读出来不到一整行的内容攒起来：一次 4KB 的读可能把一行日志切成两半，
  // 每块都直接写文件日志的话就会出来一堆碎片。文件日志输出器会自己补换行，
  // 所以只把完整的行交出去。
  QString pending;
  const auto writeCompleteLines = [this](QString text) {
    int newline = -1;
    while ((newline = text.indexOf(QLatin1Char('\n'))) >= 0) {
      QString line = text.left(newline);
      if (line.endsWith(QLatin1Char('\r'))) {
        line.chop(1);
      }
      if (!line.isEmpty()) {
        m_fileLogOutputter.write(LogLevel::Level::Print, line);
      }
      text.remove(0, newline + 1);
    }
    return text;
  };

  while (m_running) {
    const BOOL ok = ::ReadFile(m_outputReadPipe, raw, kBufSize, &bytesRead, nullptr);

    if (!ok || bytesRead == 0) {
      const DWORD err = ::GetLastError();
      if (err != NO_ERROR && err != ERROR_NO_DATA) {
        LOG_WARN("could not read from output pipe, error: %s", windowsErrorToString(err).c_str());
      }

      // 没东西可读，或者碰到 ERROR_NO_DATA 这种临时错误（管道是非阻塞的）就立刻重试。
      // 短轮询既压低日志延迟，又不至于空转。
      Arch::sleep(0.02);
      continue;
    }

    const QString decoded =
        decoder.decode(QByteArray::fromRawData(reinterpret_cast<const char *>(raw), int(bytesRead)));

    if (m_foreground) {
      // 它自己不补换行，就用进程输出里原本的换行。
      ::OutputDebugString(decoded.toStdWString().c_str());
    }

    pending = writeCompleteLines(pending + decoded);
  }

  // 循环停下时，把尾巴上攒的半行冲出去
  if (!pending.isEmpty()) {
    m_fileLogOutputter.write(LogLevel::Level::Print, pending);
  }
}

void MSWindowsWatchdog::shutdownExistingProcesses()
{
  LOG_DEBUG("shutting down any existing processes");

  const auto kAllProcesses = 0;

  // 先给正在跑的进程拍个快照
  MSWindowsHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, kAllProcesses));
  if (snapshot.get() == INVALID_HANDLE_VALUE) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not get process snapshot"));
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  PROCESSENTRY32 entry;
  entry.dwSize = sizeof(PROCESSENTRY32);

  // 拿第一个进程；这都拿不到的话，
  // 后面基本也没戏了
  BOOL gotEntry = Process32First(snapshot.get(), &entry);
  if (!gotEntry) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not get first process entry"));
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  // 接下来就一个个翻，找到目标为止
  while (gotEntry) {

    if (HANDLE handle = openProcessForKill(entry); handle != nullptr) {
      LOG_DEBUG("shutting down process, name=%s, pid=%d", entry.szExeFile, entry.th32ProcessID);
      synergy::platform::MSWindowsProcess::shutdown(handle, entry.th32ProcessID);
      CloseHandle(handle);
    }

    // 然后看下一个条目（没到头的话）
    gotEntry = Process32Next(snapshot.get(), &entry);
    if (!gotEntry) {

      DWORD err = GetLastError();
      if (err != ERROR_NO_MORE_FILES) {

        // 只要不是快照读完了，这个错才需要管
        LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not get next process entry"));
        throw std::runtime_error(windowsErrorToString(GetLastError()));
      }
    }
  }
}

MSWindowsWatchdog::ProcessState MSWindowsWatchdog::handleStartError(const std::string_view &message)
{
  m_startFailures++;

  std::string reason;
  if (!message.empty()) {
    LOG_CRIT("daemon failed to start process, error: %s", message.data());
    reason = std::string(message);
  } else {
    LOG_CRIT(QT_TRANSLATE_NOOP("EngineLogMessages", "daemon failed to start process, unknown error"));
    reason = QT_TRANSLATE_NOOP("EngineLogMessages", "daemon failed to start process, unknown error");
  }

  // 日志只有能翻到日志的人看得见。把原因交给观察者，界面才有机会说清楚
  // 到底是权限、配置文件还是别的问题。
  if (m_startFailureCallback) {
    m_startFailureCallback(reason);
  }

  // 连续失败后，指数放慢重试节奏：1 秒、2 秒、4 秒……封顶 60 秒。
  if (m_startFailures > 1) {
    const auto delaySeconds = synergy::windows::restartDelaySeconds(static_cast<unsigned>(m_startFailures));
    m_nextStartTime = Arch::time() + delaySeconds;
    LOG_WARN("start failed %d times, delaying start by %u second(s)", m_startFailures, delaySeconds);
    LOG_DEBUG("start delay, seconds=%u, time=%f", delaySeconds, m_nextStartTime.value());
    return ProcessState::StartScheduled;
  } else {
    LOG_INFO(QT_TRANSLATE_NOOP("EngineLogMessages", "retrying process start immediately"));
    m_nextStartTime.reset();
    return ProcessState::StartPending;
  }
}

std::string MSWindowsWatchdog::processStateToString(MSWindowsWatchdog::ProcessState state)
{
  switch (state) {
    using enum MSWindowsWatchdog::ProcessState;

  case Idle:
    return "Idle";
  case StartScheduled:
    return "StartScheduled";
  case StartPending:
    return "StartPending";
  case StopPending:
    return "StopPending";
  case Running:
    return "Running";
  }

  return "Unknown";
}

void MSWindowsWatchdog::initOutputReadPipe()
{
  SECURITY_ATTRIBUTES saAttr;
  saAttr.nLength = sizeof(SECURITY_ATTRIBUTES);
  saAttr.bInheritHandle = TRUE;
  saAttr.lpSecurityDescriptor = nullptr;

  if (!CreatePipe(&m_outputReadPipe, &m_outputWritePipe, &saAttr, 0)) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not create output pipe"));
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  // 把管道设成非阻塞模式，这样 Windows 服务要停的时候，
  // 输出读线程能立刻停下来，加快关闭流程。
  if (DWORD mode = PIPE_NOWAIT; !SetNamedPipeHandleState(m_outputReadPipe, &mode, nullptr, nullptr)) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not set pipe to non-blocking mode"));
    const auto err = GetLastError();
    CloseHandle(m_outputReadPipe);
    CloseHandle(m_outputWritePipe);
    m_outputReadPipe = nullptr;
    m_outputWritePipe = nullptr;
    throw std::runtime_error(windowsErrorToString(err));
  }
}

void MSWindowsWatchdog::initSasFunc()
{
  // SendSAS 函数用来给 winlogon 进程发一个 SAS（安全注意序列），
  // 目的是切到登录界面。只从 System32 加载：直接给个裸名字的话，
  // 应用目录和当前目录也会被搜索，安装位置没受保护时，
  // 低权限用户可能有机会往那里写文件。
  HINSTANCE sasLib = LoadLibraryExW(L"sas.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!sasLib) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not load sas.dll"));
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  LOG_DEBUG("loaded sas.dll, used to simulate ctrl-alt-del");
  m_sendSasFunc = (SendSas)GetProcAddress(sasLib, "SendSAS");
  if (!m_sendSasFunc) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not find SendSAS function in sas.dll"));
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  LOG_DEBUG("found SendSAS function in sas.dll");
}

void MSWindowsWatchdog::sasLoop(const void *) // NOSONAR - Thread entry point signature
{
  LOG_VERBOSE("watchdog creating sas event");

  if (m_sendSasFunc == nullptr) {
    throw std::runtime_error("SendSAS function not initialized");
  }

  while (m_running) {
    if (m_processState != ProcessState::Running) {
      LOG_VERBOSE("watchdog not running, skipping SendSAS");
      Arch::sleep(1);
      continue;
    }

    // 建一个事件，其它进程就能叫守护服务去调 `SendSAS` 函数。
    // 只允许 SYSTEM 和管理员组：只有提权后的核心能设它，
    // 低权限进程没法抢先把这个名字占掉、骗守护服务去发信号。
    MSWindowsHandle sendSasEvent(
        ArchMiscWindows::createProtectedGlobalEvent(
            LPCWSTR(kSendSasEventName), FALSE, FALSE, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)"
        )
    );
    if (sendSasEvent.get() == nullptr) {
      LOG_ERR("could not create SAS event, error: %s", windowsErrorToString(GetLastError()).c_str());
      Arch::sleep(1);
      continue;
    }

    // 等核心客户端叫守护服务去调 `SendSAS` 函数。
    if (WaitForSingleObject(sendSasEvent.get(), 1000) == WAIT_OBJECT_0) {

      // 这要能生效，必须先设 SoftwareSASGeneration 注册表键：
      //   Set-ItemProperty -Path HKLM:Software\Microsoft\Windows\CurrentVersion\Policies\System
      //     -Name SoftwareSASGeneration -Value 1
      LOG_DEBUG("calling SendSAS to simulate ctrl+alt+del");
      m_sendSasFunc(FALSE);
    }
  }
}
