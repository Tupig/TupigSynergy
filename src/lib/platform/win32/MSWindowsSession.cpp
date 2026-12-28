/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2013 - 2016 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsSession.h"

#include "MSWindowsHandle.h"
#include "arch/win32/XArchWindows.h"
#include "base/Log.h"

#include <Wtsapi32.h>
#include <stdexcept>

MSWindowsSession::MSWindowsSession() : m_activeSessionId(static_cast<DWORD>(-1))
{
}

bool MSWindowsSession::isProcessInSession(const wchar_t *name, PHANDLE process = nullptr)
{
  // 先给正在运行的进程拍个快照。
  MSWindowsHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
  if (snapshot.get() == INVALID_HANDLE_VALUE) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not get process snapshot"));
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  PROCESSENTRY32 entry;
  entry.dwSize = sizeof(PROCESSENTRY32);

  // 取第一个进程；连这一步都失败的话，后面基本也走不下去。
  BOOL gotEntry = Process32First(snapshot.get(), &entry);
  if (!gotEntry) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not get first process entry"));
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  // 用来记录进程名，便于调试。
  std::list<std::wstring> nameList;

  // 一直遍历，直到找到 winlogon.exe 的 pid。
  DWORD pid = 0;
  while (gotEntry) {

    // 别去检查系统进程。
    if (entry.th32ProcessID != 0) {

      DWORD processSessionId;
      BOOL pidToSidRet = ProcessIdToSessionId(entry.th32ProcessID, &processSessionId);

      if (!pidToSidRet) {
        // 拿不到某个进程关联的会话，直接跳过就行。
        LOG_VERBOSE(
            "could not get session id for process: %i %s, code=%i", entry.th32ProcessID, entry.szExeFile, GetLastError()
        );
        gotEntry = nextProcessEntry(snapshot.get(), &entry);
        continue;
      } else {
        // 只关注活动会话里的进程。
        if (processSessionId == m_activeSessionId) {

          // 存下进程名，便于调试时记录。
          nameList.push_back(entry.szExeFile);

          if (_wcsicmp(entry.szExeFile, name) == 0) {
            pid = entry.th32ProcessID;
          }
        }
      }
    }

    // 还没到末尾就继续处理下一项。
    gotEntry = nextProcessEntry(snapshot.get(), &entry);
  }

  std::wstring nameListJoin;
  for (std::list<std::wstring>::iterator it = nameList.begin(); it != nameList.end(); it++) {
    nameListJoin.append(*it);
    nameListJoin.append(L", ");
  }

  LOG_VERBOSE("processes in session %d: %s", m_activeSessionId, nameListJoin.c_str());

  if (pid) {
    if (process != nullptr) {
      // 取得进程，后面用它获取进程令牌。
      LOG_DEBUG("found %s in session %i", name, m_activeSessionId);
      *process = OpenProcess(MAXIMUM_ALLOWED, FALSE, pid);
      if (*process == nullptr) {
        LOG_WARN("found %s in session %i but could not open process handle", name, m_activeSessionId);
        return false;
      }
    }
    return true;
  } else {
    LOG_DEBUG("did not find %s in session %i", name, m_activeSessionId);
    return false;
  }
}

HANDLE
MSWindowsSession::getUserToken(LPSECURITY_ATTRIBUTES security)
{
  HANDLE sourceToken;
  if (!WTSQueryUserToken(m_activeSessionId, &sourceToken)) {
    LOG_ERR("could not get token from session %d", m_activeSessionId);
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  HANDLE newToken;
  if (!DuplicateTokenEx(
          sourceToken, TOKEN_ASSIGN_PRIMARY | TOKEN_ALL_ACCESS, security, SecurityImpersonation, TokenPrimary, &newToken
      )) {
    CloseHandle(sourceToken);
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not duplicate token"));
    throw std::runtime_error(windowsErrorToString(GetLastError()));
  }

  CloseHandle(sourceToken);
  LOG_DEBUG("duplicated, new token: %i", newToken);
  return newToken;
}

BOOL MSWindowsSession::hasChanged()
{
  return (m_activeSessionId != WTSGetActiveConsoleSessionId());
}

void MSWindowsSession::updateActiveSession()
{
  m_activeSessionId = WTSGetActiveConsoleSessionId();
}

BOOL MSWindowsSession::nextProcessEntry(HANDLE snapshot, LPPROCESSENTRY32 entry)
{
  // TODO: 问题 S3-2021
  // 在这里重置错误状态可以接受，但必须这么做说明之前有别的 win32 函数调用失败。
  // 每次调用 win32 函数后都应该检查错误。
  SetLastError(0);

  BOOL gotEntry = Process32Next(snapshot, entry);
  if (!gotEntry) {

    DWORD err = GetLastError();

    // 只有没到快照末尾时才抛出异常；如果不是“没有更多文件”的错误，
    // 问题可能比较严重。
    if (err != ERROR_NO_MORE_FILES) {
      LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "could not get next process entry"));
      throw std::runtime_error(windowsErrorToString(GetLastError()));
    }
  }

  return gotEntry;
}
