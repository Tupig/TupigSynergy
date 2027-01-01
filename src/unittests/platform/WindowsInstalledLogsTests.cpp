/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "platform/win32/WindowsInstalledLogs.h"

#include <QDir>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <vector>

#include <aclapi.h>
#include <sddl.h>
#include <windows.h>

using synergy::platform::hasProtectedServiceAcl;
using synergy::platform::isWindowsMsiLayout;
using synergy::platform::trustedExistingDirectory;
using synergy::platform::windowsInstalledCoreLogDirectory;
using synergy::platform::windowsInstalledLogDirectory;

namespace {

//! 取当前用户的 SID。
QString currentUserSid()
{
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    return {};
  DWORD size = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  std::vector<unsigned char> data(size);
  QString result;
  if (size && GetTokenInformation(token, TokenUser, data.data(), size, &size)) {
    LPWSTR text = nullptr;
    if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(data.data())->User.Sid, &text)) {
      result = QString::fromWCharArray(text);
      LocalFree(text);
    }
  }
  CloseHandle(token);
  return result;
}

} // namespace

//! 已安装日志目录的定位与权限判定。
//!
//! 日志目录只在 MSI 安装的布局里才存在：可执行文件在 <安装根>\bin 下，
//! 旁边有 synergy.install 标记文件。开发构建没有这个布局，日志必须落到
//! 别处——写进安装目录会让开发时的日志污染用户的正式安装。
//!
//! 布局判定依赖当前进程的可执行文件路径，改不了，所以这里能覆盖的是
//! 「不在布局时不给目录」这条边界，以及目录权限判定的规则：服务日志目录
//! 必须只有管理员能写，普通用户能往里写文件的话，服务就会拿它当日志来源，
//! 那既是信息泄露也是提权路径。
class WindowsInstalledLogsTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void testProcessIsNotInMsiLayout();
  void logDirectoryIsEmptyOutsideMsiLayout();
  void coreLogDirectoryIsEmptyOutsideMsiLayout();
  void serviceLogDirectoryIsEmptyOutsideMsiLayout();

  void serviceAclRejectsOrdinaryUserWrite();
  void serviceAclAcceptsTrustedWrites();
  void serviceAclRejectsMissingAcl();

  void accountDirectoryAcceptsItsOwnOwner();
  void accountDirectoryRejectsAnotherOwner();
  void missingDirectoryIsNotTrusted();
};

void WindowsInstalledLogsTests::testProcessIsNotInMsiLayout()
{
  // 测试可执行文件在构建目录里，不在 <安装根>\bin 下。
  QVERIFY2(!isWindowsMsiLayout(), "the test executable must not look like an installed layout");
}

void WindowsInstalledLogsTests::logDirectoryIsEmptyOutsideMsiLayout()
{
  QVERIFY(windowsInstalledLogDirectory(false).isEmpty());
}

void WindowsInstalledLogsTests::coreLogDirectoryIsEmptyOutsideMsiLayout()
{
  QVERIFY(windowsInstalledCoreLogDirectory(true).isEmpty());
  QVERIFY(windowsInstalledCoreLogDirectory(false).isEmpty());
}

void WindowsInstalledLogsTests::serviceLogDirectoryIsEmptyOutsideMsiLayout()
{
  QVERIFY(windowsInstalledLogDirectory(true).isEmpty());
}

void WindowsInstalledLogsTests::serviceAclRejectsOrdinaryUserWrite()
{
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(
      L"D:(A;;FA;;;SY)(A;;FA;;;BA)(A;;GW;;;BU)", SDDL_REVISION_1, &descriptor, nullptr
  ));
  BOOL present = FALSE;
  BOOL defaulted = FALSE;
  PACL acl = nullptr;
  const BOOL obtained = GetSecurityDescriptorDacl(descriptor, &present, &acl, &defaulted);
  const bool rejected = obtained && present && acl && !hasProtectedServiceAcl(acl);
  LocalFree(descriptor);
  QVERIFY2(rejected, "an explicit Users write grant must be rejected");
}

void WindowsInstalledLogsTests::serviceAclAcceptsTrustedWrites()
{
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(
      L"D:(A;;FA;;;SY)(A;;FA;;;BA)(A;;FR;;;BU)", SDDL_REVISION_1, &descriptor, nullptr
  ));
  BOOL present = FALSE;
  BOOL defaulted = FALSE;
  PACL acl = nullptr;
  const BOOL obtained = GetSecurityDescriptorDacl(descriptor, &present, &acl, &defaulted);
  const bool accepted = obtained && present && acl && hasProtectedServiceAcl(acl);
  LocalFree(descriptor);
  QVERIFY2(accepted, "trusted writes and an ordinary read grant should be accepted");
}

void WindowsInstalledLogsTests::serviceAclRejectsMissingAcl()
{
  // 拿不到访问控制表就不能放行。
  QVERIFY(!hasProtectedServiceAcl(nullptr));
}

void WindowsInstalledLogsTests::accountDirectoryAcceptsItsOwnOwner()
{
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto sid = currentUserSid();
  QVERIFY(!sid.isEmpty());

  // 属主就是当前用户：账号自己的目录允许。
  QVERIFY(trustedExistingDirectory(dir.path(), sid, false));
}

void WindowsInstalledLogsTests::accountDirectoryRejectsAnotherOwner()
{
  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  // 属主对不上：不是这个账号的目录，不能给。
  QVERIFY(!trustedExistingDirectory(dir.path(), QStringLiteral("S-1-5-21-1-2-3-1001"), false));
}

void WindowsInstalledLogsTests::missingDirectoryIsNotTrusted()
{
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto missing = QDir(dir.path()).filePath(QStringLiteral("not-there"));

  QVERIFY(!trustedExistingDirectory(missing, currentUserSid(), false));
  QVERIFY(!trustedExistingDirectory(missing, currentUserSid(), true));
}

QTEST_GUILESS_MAIN(WindowsInstalledLogsTests)
#include "WindowsInstalledLogsTests.moc"
