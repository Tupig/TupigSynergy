/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "WindowsDataPaths.h"

#include <QDir>
#include <QFileInfo>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <wtsapi32.h>

#include <array>
#include <cstddef>
#include <string>

namespace synergy::platform {
namespace {

DWORD fileAttributes(const QString &path)
{
  return GetFileAttributesW(QDir::toNativeSeparators(path).toStdWString().c_str());
}

std::wstring tokenSid(HANDLE token)
{
  alignas(TOKEN_USER) std::array<std::byte, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE> storage{};
  DWORD length = 0;
  if (!GetTokenInformation(token, TokenUser, storage.data(), static_cast<DWORD>(storage.size()), &length))
    return {};

  LPWSTR sidText = nullptr;
  const auto *user = reinterpret_cast<const TOKEN_USER *>(storage.data());
  if (!ConvertSidToStringSidW(user->User.Sid, &sidText))
    return {};

  const std::wstring result(sidText);
  LocalFree(sidText);
  return result;
}

bool hasTrustedOwner(const std::wstring &path, const QString &sid)
{
  const HANDLE directory = CreateFileW(
      path.c_str(), READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr
  );
  if (directory == INVALID_HANDLE_VALUE)
    return false;

  BY_HANDLE_FILE_INFORMATION info{};
  PSID owner = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  const bool valid =
      GetFileInformationByHandle(directory, &info) && (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
      (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
      GetSecurityInfo(
          directory, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &descriptor
      ) == ERROR_SUCCESS &&
      owner != nullptr;
  LPWSTR ownerText = nullptr;
  bool trusted = false;
  if (valid && ConvertSidToStringSidW(owner, &ownerText)) {
    trusted = IsWellKnownSid(owner, WinLocalSystemSid) || IsWellKnownSid(owner, WinBuiltinAdministratorsSid) ||
              QString::fromWCharArray(ownerText) == sid;
    LocalFree(ownerText);
  }
  if (descriptor)
    LocalFree(descriptor);
  CloseHandle(directory);
  return trusted;
}

} // namespace

bool windowsIsPlainDirectory(const QString &path)
{
  const DWORD attrs = fileAttributes(path);
  return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
         (attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
}

std::wstring windowsProcessSid()
{
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    return {};
  const auto sid = tokenSid(token);
  CloseHandle(token);
  return sid;
}

std::wstring windowsConsoleUserSid()
{
  const DWORD session = WTSGetActiveConsoleSessionId();
  if (session == 0xFFFFFFFF)
    return {};
  HANDLE token = nullptr;
  if (!WTSQueryUserToken(session, &token))
    return {};
  const auto sid = tokenSid(token);
  CloseHandle(token);
  return sid;
}

QString windowsInstallRoot()
{
  // The core's command line parser can read settings before QApplication exists.
  // Resolve the executable from Win32 so the result does not depend on Qt startup.
  static const auto root = []() -> QString {
    constexpr DWORD maxPathLength = 32768;
    std::wstring path(maxPathLength, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), maxPathLength);
    if (length == 0 || length >= maxPathLength)
      return {};

    path.resize(length);
    const auto executableDir = QFileInfo(QString::fromStdWString(path)).absoluteDir();
    if (executableDir.dirName().compare(QStringLiteral("bin"), Qt::CaseInsensitive) != 0)
      return {};

    const auto marker = executableDir.filePath(QStringLiteral("synergy.install"));
    const DWORD attributes = fileAttributes(marker);
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0)
      return {};

    return QDir::cleanPath(executableDir.absoluteFilePath(QStringLiteral("..")));
  }();
  return root;
}

QString windowsAccountDirectory(const QString &parentDirectory)
{
  if (!windowsIsPlainDirectory(parentDirectory))
    return {};

  const auto sid = QString::fromStdWString(windowsProcessSid());
  if (sid.isEmpty())
    return {};

  const auto path = QDir(parentDirectory).filePath(sid);
  const auto nativePath = QDir::toNativeSeparators(path).toStdWString();
  const auto sddl = QStringLiteral("D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;%1)").arg(sid).toStdWString();
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
    return {};

  SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
  const BOOL created = CreateDirectoryW(nativePath.c_str(), &security);
  const DWORD error = created ? ERROR_SUCCESS : GetLastError();
  LocalFree(descriptor);
  if (created || (error == ERROR_ALREADY_EXISTS && hasTrustedOwner(nativePath, sid)))
    return path;

  return {};
}

bool windowsServiceInputIsRegularFile(const QString &path)
{
  return WindowsServiceInputPin(path).isValid();
}

WindowsServiceInputPin::WindowsServiceInputPin(const QString &path)
{
  const auto parent = QFileInfo(path).absolutePath();
  const std::array<QString, 3> paths{QFileInfo(parent).absolutePath(), parent, path};
  for (size_t i = 0; i < paths.size(); ++i) {
    const bool directory = i < paths.size() - 1;
    const auto nativePath = QDir::toNativeSeparators(paths[i]).toStdWString();
    const HANDLE handle = CreateFileW(
        nativePath.c_str(), GENERIC_READ, directory ? FILE_SHARE_READ | FILE_SHARE_WRITE : FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr
    );
    if (handle == INVALID_HANDLE_VALUE)
      return;

    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory ||
        (!directory && info.nNumberOfLinks != 1)) {
      CloseHandle(handle);
      return;
    }
    m_handles[i] = handle;
  }
}

WindowsServiceInputPin::~WindowsServiceInputPin()
{
  for (auto handle = m_handles.rbegin(); handle != m_handles.rend(); ++handle) {
    if (*handle)
      CloseHandle(*handle);
  }
}

bool WindowsServiceInputPin::isValid() const
{
  return m_handles.back() != nullptr;
}

} // namespace synergy::platform
