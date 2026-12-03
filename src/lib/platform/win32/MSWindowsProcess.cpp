/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Deskflow Developers
 * SPDX-FileCopyrightText: (C) 2025 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsProcess.h"

#include "MSWindowsSession.h"
#include "arch/win32/XArchWindows.h"
#include "base/Log.h"
#include "common/Constants.h"
#include "common/ExitCodes.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <UserEnv.h>

#include <string>
#include <vector>

namespace {

std::wstring quoteWindowsArgument(const std::wstring &arg)
{
  if (arg.empty())
    return L"\"\"";
  if (arg.find_first_of(L" \t\"") == std::wstring::npos)
    return arg;

  std::wstring out = L"\"";
  int backslashes = 0;
  for (const wchar_t ch : arg) {
    if (ch == L'\\') {
      ++backslashes;
      continue;
    }
    if (ch == L'"')
      out.append(static_cast<size_t>(backslashes) * 2 + 1, L'\\');
    else
      out.append(static_cast<size_t>(backslashes), L'\\');
    out.push_back(ch);
    backslashes = 0;
  }
  out.append(static_cast<size_t>(backslashes) * 2, L'\\');
  out.push_back(L'"');
  return out;
}

} // namespace

namespace synergy::platform {

MSWindowsProcess::MSWindowsProcess(const std::wstring &command, HANDLE stdOutput, HANDLE stdError)
    : m_command(command),
      m_stdOutput(stdOutput),
      m_stdError(stdError)
{
}

MSWindowsProcess::~MSWindowsProcess()
{
  if (m_childJob != nullptr)
    CloseHandle(m_childJob);
  if (m_info.hProcess != nullptr)
    CloseHandle(m_info.hProcess);
  if (m_info.hThread != nullptr)
    CloseHandle(m_info.hThread);
}

bool MSWindowsProcess::createChildJob()
{
  m_childJob = CreateJobObjectW(nullptr, nullptr);
  if (m_childJob == nullptr)
    return false;

  // Closing the watchdog's last job handle also ends its core if the
  // service itself crashes. The first assigned process establishes the job's
  // session, so the watchdog can stay in session 0.
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  return SetInformationJobObject(m_childJob, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) != FALSE;
}

BOOL MSWindowsProcess::finishChildLaunch(BOOL created)
{
  if (!created)
    return FALSE;

  // The new process stays suspended until it belongs to this job. If job
  // assignment fails, stop only that child, never other copies of the image.
  if (AssignProcessToJobObject(m_childJob, m_info.hProcess) && ResumeThread(m_info.hThread) != static_cast<DWORD>(-1))
    return TRUE;

  const auto error = GetLastError();
  TerminateProcess(m_info.hProcess, 1);
  SetLastError(error);
  return FALSE;
}

BOOL MSWindowsProcess::startInForeground()
{
  if (!createChildJob())
    return FALSE;

  // show the console window when in foreground mode,
  // so we can close it gracefully, but minimize it
  // so it doesn't get in the way.
  STARTUPINFO si;
  setStartupInfo(si);
  si.dwFlags |= STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_MINIMIZE;

  // CreateProcessW writes into the command line. c_str() is const, so copy first.
  std::wstring commandLine = m_command;
  return finishChildLaunch(CreateProcess(
      nullptr, commandLine.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, nullptr, &si, &m_info
  ));
}

BOOL MSWindowsProcess::startAsUser(HANDLE userToken, LPSECURITY_ATTRIBUTES sa)
{
  if (!createChildJob()) {
    const auto error = GetLastError();
    CloseHandle(userToken);
    SetLastError(error);
    return FALSE;
  }

  STARTUPINFO si;
  setStartupInfo(si);

  LPVOID environment;
  if (!CreateEnvironmentBlock(&environment, userToken, FALSE)) {
    const DWORD error = GetLastError();
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not create environment block"));
    // this function takes ownership of the token on every path
    CloseHandle(userToken);
    throw std::runtime_error(windowsErrorToString(error));
  }

  const DWORD creationFlags = NORMAL_PRIORITY_CLASS | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED;
  std::wstring commandLine = m_command;
  const BOOL created = finishChildLaunch(CreateProcessAsUser(
      userToken, nullptr, commandLine.data(), sa, nullptr, TRUE, creationFlags, environment, nullptr, &si, &m_info
  ));
  const DWORD error = created ? ERROR_SUCCESS : GetLastError();

  DestroyEnvironmentBlock(environment);
  CloseHandle(userToken);
  SetLastError(error);

  return created;
}

void MSWindowsProcess::setStartupInfo(STARTUPINFO &si)
{
  static wchar_t g_desktopName[] = L"winsta0\\Default"; // NOSONAR -- Idiomatic Win32

  ZeroMemory(&si, sizeof(STARTUPINFO));
  si.cb = sizeof(STARTUPINFO);
  si.lpDesktop = g_desktopName;
  si.hStdOutput = m_stdOutput;
  si.hStdError = m_stdError;
  si.dwFlags |= STARTF_USESTDHANDLES;
}

DWORD MSWindowsProcess::waitForExit()
{
  const auto kMaxWaitMilliseconds = 10000;

  LOG_DEBUG("waiting for process to exit, pid: %lu", m_info.dwProcessId);
  if (WaitForSingleObject(m_info.hProcess, kMaxWaitMilliseconds) != WAIT_OBJECT_0) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "process did not exit within the expected time"));
    TerminateProcess(m_info.hProcess, 1);
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  DWORD exitCode = 0;
  if (!GetExitCodeProcess(m_info.hProcess, &exitCode)) {
    LOG_ERR("failed to get exit code, error: %lu", GetLastError());
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  if (exitCode != 0) {
    LOG_WARN("process failed with exit code: %lu", exitCode);
  } else {
    LOG_DEBUG("process exited with code: %lu", exitCode);
  }

  return exitCode;
}

void MSWindowsProcess::shutdown(int timeout)
{
  shutdown(m_info.hProcess, m_info.dwProcessId, timeout);
}

void MSWindowsProcess::shutdown(HANDLE handle, DWORD pid, int timeout)
{
  LOG_DEBUG("shutting down process %d", pid);

  if (handle == nullptr) {
    LOG_ERR("invalid process handle, cannot shutdown process %d", pid);
    return;
  }

  if (pid == 0) {
    LOG_ERR("invalid process id, cannot shutdown process %d", pid);
    return;
  }

  LOG_DEBUG("sending close event to close process gracefully");
  const auto eventName = kCloseEventName + std::to_wstring(pid);
  HANDLE hCloseEvent = OpenEventW(EVENT_MODIFY_STATE, FALSE, eventName.c_str());
  if (hCloseEvent != nullptr) { // NOSONAR -- Readability
    SetEvent(hCloseEvent);
    CloseHandle(hCloseEvent);
  } else {
    // This is expected to fail when no server/client is running.
    LOG_DEBUG("could not send close event to process");
  }

  DWORD exitCode = 0;
  if (GetExitCodeProcess(handle, &exitCode)) {
    if (exitCode == STILL_ACTIVE) {
      LOG_DEBUG("process %d is still running", pid);
    } else {
      // Don't bother shutting down a process that has already exited.
      LOG_DEBUG("process %d is already shutdown", pid);
      return;
    }
  } else {
    LOG_ERR(
        "failed to get process exit code for process %d, error: %s", pid, windowsErrorToString(GetLastError()).c_str()
    );
  }

  // Wait for process to exit gracefully.
  LOG_DEBUG("waiting for process %d to exit gracefully", pid);
  DWORD waitResult = WaitForSingleObject(handle, timeout * 1000);
  if (waitResult == WAIT_OBJECT_0) { // NOSONAR - Readability
    if (!GetExitCodeProcess(handle, &exitCode)) {
      LOG_ERR(
          "failed to get exit code after process exit for process %d, error: %s", pid,
          windowsErrorToString(GetLastError()).c_str()
      );
    }

    LOG_DEBUG("process %d was shutdown gracefully with exit code %d", pid, exitCode);
    return;

  } else if (waitResult == WAIT_TIMEOUT) {
    LOG_WARN("process %d did not exit within the expected time", pid);
  } else {
    LOG_ERR("error waiting for process %d to exit, error: %s", pid, windowsErrorToString(GetLastError()).c_str());
  }

  // Last resort, terminate the process forcefully.
  if (TerminateProcess(handle, s_exitSuccess)) {
    LOG_WARN("forcefully terminated process %d", pid);
  } else {
    LOG_ERR("failed to terminate process %d, error: %s", pid, windowsErrorToString(GetLastError()).c_str());
  }
}

bool MSWindowsProcess::startDetachedAsSessionUser(
    const std::wstring &application, const std::vector<std::wstring> &arguments
)
{
  if (application.empty()) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "refusing to start a detached process without an application path"));
    return false;
  }

  MSWindowsSession session;
  session.updateActiveSession();

  HANDLE userToken = nullptr;
  try {
    userToken = session.getUserToken(nullptr);
  } catch (const std::runtime_error &e) {
    LOG_ERR("could not get session user token: %s", e.what());
    return false;
  }

  LPVOID environment = nullptr;
  if (!CreateEnvironmentBlock(&environment, userToken, FALSE)) {
    LOG_ERR("could not create environment block, error: %s", windowsErrorToString(GetLastError()).c_str());
    CloseHandle(userToken);
    return false;
  }

  STARTUPINFOW si = {};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi = {};

  std::wstring commandLine = quoteWindowsArgument(application);
  for (const auto &argument : arguments)
    commandLine += L' ' + quoteWindowsArgument(argument);
  const DWORD flags = CREATE_UNICODE_ENVIRONMENT | CREATE_NEW_CONSOLE;

  LOG_DEBUG("starting detached process as session user, command: %ls", commandLine.c_str());
  const BOOL ok = CreateProcessAsUserW(
      userToken, application.c_str(), commandLine.data(), nullptr, nullptr, FALSE, flags, environment, nullptr, &si, &pi
  );
  const DWORD error = ok ? ERROR_SUCCESS : GetLastError();

  DestroyEnvironmentBlock(environment);
  CloseHandle(userToken);

  if (!ok) {
    LOG_ERR("could not start process as session user, error: %s", windowsErrorToString(error).c_str());
    return false;
  }

  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);
  return true;
}

} // namespace synergy::platform
