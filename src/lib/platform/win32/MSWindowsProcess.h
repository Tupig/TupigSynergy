/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <string>
#include <vector>

namespace synergy::platform {

namespace { // NOSONAR -- Deliberate anonymous
const auto kDefaultShutdownTimeout = 10;
}

class MSWindowsProcess
{
public:
  explicit MSWindowsProcess(const std::wstring &command, HANDLE stdOutput = nullptr, HANDLE stdError = nullptr);
  ~MSWindowsProcess();

  BOOL startInForeground();
  BOOL startAsUser(HANDLE userToken, LPSECURITY_ATTRIBUTES sa);
  void shutdown(int timeout = kDefaultShutdownTimeout);
  DWORD waitForExit();

  PROCESS_INFORMATION info() const
  {
    return m_info;
  }

  static void shutdown(HANDLE handle, DWORD pid, int timeout = kDefaultShutdownTimeout);

  /// 用当前控制台用户的令牌启动 @p application，子进程因此不会继承调用方的
  /// 提权状态。@p arguments 不经过 PATH 解析。
  static bool startDetachedAsSessionUser(const std::wstring &application, const std::vector<std::wstring> &arguments);

private:
  void setStartupInfo(STARTUPINFO &si);

  std::wstring m_command;
  HANDLE m_stdOutput;
  HANDLE m_stdError;
  PROCESS_INFORMATION m_info;
  BOOL m_createProcessResult = FALSE;
};

} // namespace synergy::platform
