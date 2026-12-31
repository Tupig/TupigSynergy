/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "IpcToken.h"

#include "common/Settings.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>

#include <string>
#include <vector>

#if defined(Q_OS_WIN)
#include "platform/win32/WindowsDataPaths.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <aclapi.h>
#include <sddl.h>
#endif

namespace synergy {
namespace {

#if defined(Q_OS_WIN)
void appendAce(
    std::wstring &sddl, const wchar_t *flags, const wchar_t *rights, const std::wstring &sid,
    std::vector<std::wstring> &seen
)
{
  if (sid.empty())
    return;
  for (const auto &existing : seen) {
    if (existing == sid)
      return;
  }
  seen.push_back(sid);
  sddl += L"(A;";
  sddl += flags;
  sddl += L";";
  sddl += rights;
  sddl += L";;;";
  sddl += sid;
  sddl += L")";
}

std::wstring tokenFileSddl()
{
  // SYSTEM and Administrators can replace the token. The active console user
  // can read it. Interactive (IU) is absent. The writing process is added only
  // when the console user cannot be resolved (a desktop core is not SYSTEM, so
  // WTSQueryUserToken fails); otherwise that process would be a fourth principal.
  std::wstring sddl = L"D:P";
  std::vector<std::wstring> seen;
  appendAce(sddl, L"", L"GA", L"SY", seen);
  appendAce(sddl, L"", L"GA", L"BA", seen);
  const auto process = platform::windowsProcessSid();
  const auto console = platform::windowsConsoleUserSid();
  if (!console.empty()) {
    appendAce(sddl, L"", console == process ? L"GA" : L"GR", console, seen);
  } else {
    appendAce(sddl, L"", L"GA", process, seen);
  }
  return sddl;
}

std::wstring systemDirSddl(bool interactiveRead)
{
  // SYSTEM, Administrators, and the active console user can write shared
  // application data. Only directories with no private inputs allow other
  // interactive users to inherit read and traverse access.
  std::wstring sddl = L"D:P";
  std::vector<std::wstring> seen;
  appendAce(sddl, L"OICI", L"FA", L"SY", seen);
  appendAce(sddl, L"OICI", L"FA", L"BA", seen);
  if (interactiveRead)
    appendAce(sddl, L"OICI", L"GRGX", L"IU", seen);
  const auto process = platform::windowsProcessSid();
  const auto console = platform::windowsConsoleUserSid();
  appendAce(sddl, L"OICI", L"FA", console.empty() ? process : console, seen);
  return sddl;
}
#endif

bool restrictTokenFile(const QString &path)
{
#if defined(Q_OS_WIN)
  if (!QFileInfo::exists(path))
    return false;

  const auto sddl = tokenFileSddl();
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
    return false;

  BOOL present = FALSE;
  BOOL defaulted = FALSE;
  PACL dacl = nullptr;
  if (!GetSecurityDescriptorDacl(descriptor, &present, &dacl, &defaulted) || !present || dacl == nullptr) {
    LocalFree(descriptor);
    return false;
  }

  // Named string, not a temporary c_str(): SetNamedSecurityInfoW keeps the pointer.
  std::wstring nativePath = path.toStdWString();
  const DWORD status = SetNamedSecurityInfoW(
      nativePath.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr,
      nullptr, dacl, nullptr
  );
  LocalFree(descriptor);
  return status == ERROR_SUCCESS;
#else
  if (!QFileInfo::exists(path))
    return false;
  return QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
}

} // namespace

QString ipcTokenPath(const QString &serverName)
{
  // Installed Windows shares this directory between the SYSTEM service and
  // the interactive GUI. The token itself has its own restricted DACL.
  return QDir(Settings::settingsPath()).filePath(serverName + QStringLiteral(".ipc-token"));
}

QString generateIpcToken()
{
  QByteArray bytes(32, Qt::Uninitialized);
  for (int i = 0; i < bytes.size(); ++i)
    bytes[i] = static_cast<char>(QRandomGenerator::system()->bounded(256));
  return QString::fromLatin1(bytes.toHex());
}

QString readIpcToken(const QString &serverName)
{
  QFile file(ipcTokenPath(serverName));
  if (!file.open(QIODevice::ReadOnly))
    return {};
  return QString::fromUtf8(file.readAll()).trimmed();
}

bool writeIpcToken(const QString &serverName, const QString &token)
{
  if (token.isEmpty())
    return false;

  const auto path = ipcTokenPath(serverName);
  const auto dir = QFileInfo(path).absolutePath();
  if (!QDir().mkpath(dir))
    return false;
  // best effort defense in depth: harden the machine-wide directory so other
  // local users cannot replace or tamper with its contents; the token file
  // itself is restricted explicitly below and remains protected either way
  if (!restrictSystemDirectoryPermissions(dir)) {
    qWarning().noquote(
    ) << QCoreApplication::translate("EngineLogFormats", "failed to restrict the system directory: %1").arg(dir);
  }

  const auto bytes = token.toUtf8();
#if defined(Q_OS_WIN)
  // Replace any previous file so CreateFile applies the DACL at creation.
  // Opening an existing file and restricting it afterwards leaves a window
  // where the inherited DACL still allows every interactive user to read.
  if (QFileInfo::exists(path) && !QFile::remove(path))
    return false;

  const auto sddl = tokenFileSddl();
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
    return false;

  SECURITY_ATTRIBUTES attributes{};
  attributes.nLength = sizeof(attributes);
  attributes.lpSecurityDescriptor = descriptor;
  attributes.bInheritHandle = FALSE;
  const auto nativePath = path.toStdWString();
  const HANDLE handle =
      CreateFileW(nativePath.c_str(), GENERIC_WRITE, 0, &attributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  LocalFree(descriptor);
  if (handle == INVALID_HANDLE_VALUE)
    return false;

  DWORD written = 0;
  const BOOL wrote = WriteFile(handle, bytes.constData(), static_cast<DWORD>(bytes.size()), &written, nullptr);
  CloseHandle(handle);
  if (!wrote || written != static_cast<DWORD>(bytes.size()) || !restrictTokenFile(path)) {
    QFile::remove(path);
    return false;
  }
  return true;
#else
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
    return false;
  if (!file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) || file.write(bytes) != bytes.size()) {
    file.close();
    QFile::remove(path);
    return false;
  }
  file.close();
  return true;
#endif
}

bool refreshIpcTokenAccess(const QString &serverName)
{
  return restrictTokenFile(ipcTokenPath(serverName));
}

bool restrictSecretFilePermissions(const QString &path)
{
  return restrictTokenFile(path);
}

bool restrictSystemDirectoryPermissions(const QString &path, bool interactiveRead)
{
#if defined(Q_OS_WIN)
  if (!QDir().mkpath(path))
    return false;

  const auto sddl = systemDirSddl(interactiveRead);
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) {
    qWarning().noquote(
    ) << QCoreApplication::translate("EngineLogFormats", "failed to build the security descriptor for %1").arg(path);
    return false;
  }

  BOOL present = FALSE;
  BOOL defaulted = FALSE;
  PACL dacl = nullptr;
  if (!GetSecurityDescriptorDacl(descriptor, &present, &dacl, &defaulted) || !present || dacl == nullptr) {
    LocalFree(descriptor);
    qWarning().noquote(
    ) << QCoreApplication::translate("EngineLogFormats", "system directory security descriptor has no DACL: %1")
             .arg(path);
    return false;
  }

  const auto nativePath = QDir::toNativeSeparators(path).toStdWString();
  const HANDLE directory = CreateFileW(
      nativePath.c_str(), READ_CONTROL | WRITE_DAC, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr
  );
  BY_HANDLE_FILE_INFORMATION info{};
  if (directory == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(directory, &info) ||
      (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
      (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
    if (directory != INVALID_HANDLE_VALUE)
      CloseHandle(directory);
    LocalFree(descriptor);
    return false;
  }

  const DWORD status = SetSecurityInfo(
      directory, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr,
      dacl, nullptr
  );
  LocalFree(descriptor);
  CloseHandle(directory);
  if (status != ERROR_SUCCESS) {
    qWarning(
        qUtf8Printable(
            QCoreApplication::translate("EngineLogFormats", "failed to restrict the system directory (error %lu): %s")
        ),
        static_cast<unsigned long>(status), qPrintable(path)
    );
    return false;
  }

  // Best effort: hand ownership to Administrators so a standard user who
  // created the directory first cannot silently re-grant themselves access
  // through the owner's implicit WRITE_DAC right.  This can fail when the
  // caller lacks the required privilege; the explicit DACL above still
  // keeps other local users out.
  const HANDLE ownerHandle = CreateFileW(
      nativePath.c_str(), WRITE_OWNER, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr
  );
  PSECURITY_DESCRIPTOR ownerDescriptor = nullptr;
  if (ownerHandle != INVALID_HANDLE_VALUE && GetFileInformationByHandle(ownerHandle, &info) &&
      (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
      (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
      ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BA", SDDL_REVISION_1, &ownerDescriptor, nullptr)) {
    PSID owner = nullptr;
    BOOL ownerDefaulted = FALSE;
    if (GetSecurityDescriptorOwner(ownerDescriptor, &owner, &ownerDefaulted) && owner != nullptr) {
      SetSecurityInfo(ownerHandle, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, owner, nullptr, nullptr, nullptr);
    }
    LocalFree(ownerDescriptor);
  }
  if (ownerHandle != INVALID_HANDLE_VALUE)
    CloseHandle(ownerHandle);
  return true;
#else
  Q_UNUSED(path);
  Q_UNUSED(interactiveRead);
  return true;
#endif
}

} // namespace synergy
