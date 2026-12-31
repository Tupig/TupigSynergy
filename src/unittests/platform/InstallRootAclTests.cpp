/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "msi-acl/InstallRootAcl.h"

#include <QDir>
#include <QTemporaryDir>
#include <QtTest>

#include <aclapi.h>
#include <sddl.h>
#include <windows.h>

#include <memory>
#include <vector>

using synergy::msi::safeDestination;

namespace {

//! 安装根的权限检查。
//!
//! 这是 MSI 的两道门禁共用的判定：装之前要确认能往安装根里写，搬数据
//! 之前要确认能把数据搬进去。两道门禁必须给出同一个结论，否则升级会在
//! 中途失败。
//!
//! 这里测的是策略本身：全新安装和升级对「继承来的写权限」处理相同，
//! 显式授予的写权限两者都拒绝。
class InstallRootAclTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void initTestCase();
  void cleanupTestCase();

  // 全新安装
  void freshInstallAcceptsMissingRoot();
  void freshInstallAcceptsEmptyExistingRoot();
  void freshInstallAcceptsRootOnLooseParent();

  // 升级
  void upgradeAcceptsExistingRoot();
  void upgradeRejectsMissingRoot();

  // 两种情形都拒绝
  void explicitWriteGrantIsRefused();
  void reparsePointIsRefused();

private:
  //! 给目录加一条给 Authenticated Users 的写授权。
  //!
  //! 返回 false 表示这台机器不允许改权限，用例跳过。
  static bool grantWriteToAuthenticatedUsers(const QString &directory, DWORD rights);

  //! 把目录属主设成 Administrators，让它成为可信祖先。
  static bool makeTrusted(const QString &directory);

  //! 把路径每一级的属主打进日志。
  static void reportAncestors(const QString &root);

  QString m_base;
  //! 祖先是否由可信主体拥有。没有时需要它的用例各自跳过。
  bool m_haveTrustedBase = false;
};

void InstallRootAclTests::initTestCase()
{
  // 安装根的祖先必须由可信主体拥有，否则检查会正确地拒绝它。
  //
  // 这对测试位置有硬要求：safeDestination 从卷根往下逐级检查，
  // 每一级祖先都要么属主可信，要么整条链都是继承来的写权限。
  //
  // 常见的临时目录不行：%TEMP% 通常在 C:\Users\<名字>\AppData\Local\Temp 下，
  // 那一整串的属主都是当前用户——普通用户，trustedPrincipal 不认。测试放在
  // 那里必然被拒，测的就不是被测逻辑了。
  //
  // 真实安装的路径是 C:\Program Files\TuPig Synergy：卷根由 TrustedInstaller
  // 拥有，Program Files 由它拥有。测试照这个形状来。
  //
  // 优先用 C:\Windows\Temp：祖先链 C:\ → C:\Windows → C:\Windows\Temp 的
  // 属主分别是 TrustedInstaller、TrustedInstaller、SYSTEM，全是可信主体，
  // 而普通用户在它下面能建目录。卷根的直接子目录也对，但那里要管理员权限。
  m_base = QStringLiteral("C:/Windows/Temp/TuPigInstallRootAclTests");
  if (!QDir().mkpath(m_base)) {
    // 退到卷根的直接子目录。那需要管理员权限，建不出来就说明这台机器
    // 权限不足，需要可信祖先的用例各自跳过。
    const auto volume = QDir(QDir::tempPath()).rootPath();
    m_base = QDir(volume).filePath(QStringLiteral("TuPigInstallRootAclTests"));
    QDir(m_base).removeRecursively();
    if (!QDir().mkpath(m_base)) {
      m_haveTrustedBase = false;
      return;
    }
  }
  qWarning("测试根目录: %s", qPrintable(m_base));
  m_haveTrustedBase = makeTrusted(m_base);
  qWarning("属主改为可信主体: %s", m_haveTrustedBase ? "成功" : "失败");
  reportAncestors(m_base);
}

//! 把路径每一级的属主和信任状态打进日志。
//!
//! safeDestination 从卷根往下逐级检查，被拒时只说"不行"，不说卡在哪一级。
//! 这里把中间状态摊开，失败时日志里能直接看到原因。
void InstallRootAclTests::reportAncestors(const QString &root)
{
  // 从完整路径开始，一级一级往上走到卷根。
  // 不要用 QDir::rootPath() 当起点：它只给驱动器根，中间各级就漏了。
  auto current = QDir::cleanPath(root);
  qWarning("=== 安装根路径的各级属主 ===");
  for (;;) {
    const auto info = QFileInfo(current);
    auto owner = QStringLiteral("(读不到)");
    bool trusted = false;
    HANDLE handle = CreateFileW(
        reinterpret_cast<LPCWSTR>(current.utf16()), READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr
    );
    if (handle != INVALID_HANDLE_VALUE) {
      PSID ownerSid = nullptr;
      if (GetSecurityInfo(
              handle, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &ownerSid, nullptr, nullptr, nullptr, nullptr
          ) == ERROR_SUCCESS &&
          ownerSid) {
        LPWSTR sidText = nullptr;
        if (ConvertSidToStringSidW(ownerSid, &sidText)) {
          owner = QString::fromWCharArray(sidText);
          LocalFree(sidText);
        }
        trusted = synergy::msi::trustedPrincipal(ownerSid);
      }
      CloseHandle(handle);
    }
    qWarning("  %s 属主=%s 可信=%s", qPrintable(current), qPrintable(owner), trusted ? "是" : "否");

    const auto separator = current.lastIndexOf('/');
    if (separator <= 0)
      break;
    current = current.left(separator);
    if (current.endsWith(QLatin1String(":/")))
      break;
  }
}

void InstallRootAclTests::cleanupTestCase()
{
  QDir(m_base).removeRecursively();
}

//! 把目录的属主设成 Administrators。
//!
//! 返回 false 表示这台机器不允许改属主（需要管理员权限），需要可信祖先的
//! 用例各自跳过。
bool InstallRootAclTests::makeTrusted(const QString &directory)
{
  // 用 icacls 而不是 SetNamedSecurityInfoW：前者走的是文件系统自己的属主
  // 设置路径，只需要对该目录有 WRITE_OWNER 权限；后者要求
  // SeTakeOwnershipPrivilege，管理员在受限环境下也可能拿不到。
  //
  // *S-1-5-32-544 是 BUILTIN\Administrators 的 SID。用 SID 而不是名字，
  // 免得受系统语言影响——中文 Windows 上组名是「管理员」。
  const auto path = directory.toStdWString();
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  startup.dwFlags = STARTF_USESHOWWINDOW;
  startup.wShowWindow = SW_HIDE;

  std::wstring command =
      QStringLiteral("icacls.exe \"%1\" /setowner *S-1-5-32-544").arg(QString::fromStdWString(path)).toStdWString();
  std::wstring mutableCommand = command;
  mutableCommand.push_back(L'\0');

  PROCESS_INFORMATION info{};
  if (!CreateProcessW(
          nullptr, mutableCommand.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info
      )) {
    qWarning("改属主失败，无法启动 icacls：%lu", GetLastError());
    return false;
  }
  WaitForSingleObject(info.hProcess, 10000);
  DWORD exitCode = 1;
  GetExitCodeProcess(info.hProcess, &exitCode);
  CloseHandle(info.hThread);
  CloseHandle(info.hProcess);
  if (exitCode != 0) {
    qWarning("icacls 改属主失败，退出码 %lu", exitCode);
    return false;
  }
  return true;
}

bool InstallRootAclTests::grantWriteToAuthenticatedUsers(const QString &directory, DWORD rights)
{
  const auto path = std::wstring(directory.toStdWString());
  HANDLE handle = CreateFileW(
      path.c_str(), WRITE_DAC | READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS, nullptr
  );
  if (handle == INVALID_HANDLE_VALUE)
    return false;

  PACL dacl = nullptr;
  const auto info =
      GetSecurityInfo(handle, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr, nullptr);
  if (info != ERROR_SUCCESS) {
    CloseHandle(handle);
    return false;
  }

  // 逐字段赋值：TRUSTEE_W 的字段顺序与聚合初始化不同，
  // 写错了编译器才会指出来，聚合初始化只会静默填错位置。
  EXPLICIT_ACCESS_W entry{};
  entry.grfAccessPermissions = rights;
  entry.grfAccessMode = SET_ACCESS;
  entry.grfInheritance = NO_INHERITANCE;
  entry.Trustee.pMultipleTrustee = nullptr;
  entry.Trustee.MultipleTrusteeOperation = NO_MULTIPLE_TRUSTEE;
  entry.Trustee.TrusteeForm = TRUSTEE_IS_NAME;
  entry.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
  entry.Trustee.ptstrName = const_cast<LPWSTR>(L"Authenticated Users");
  PACL merged = nullptr;
  bool done = false;
  if (SetEntriesInAclW(1, &entry, dacl, &merged) == ERROR_SUCCESS) {
    done = SetSecurityInfo(handle, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, merged, nullptr) ==
           ERROR_SUCCESS;
    LocalFree(merged);
  }
  CloseHandle(handle);
  return done;
}

//! 全新安装：安装根还不存在，安装器会创建它。
void InstallRootAclTests::freshInstallAcceptsMissingRoot()
{
  if (!m_haveTrustedBase)
    QSKIP("the ancestor of the install root is not owned by a trusted principal here");
  const auto root = QDir(m_base).filePath(QStringLiteral("Fresh/missing"));
  QVERIFY(safeDestination(root.toStdWString(), false));
}

//! 全新安装：用户先建好了一个空目录。
void InstallRootAclTests::freshInstallAcceptsEmptyExistingRoot()
{
  if (!m_haveTrustedBase)
    QSKIP("the ancestor of the install root is not owned by a trusted principal here");
  const auto root = QDir(m_base).filePath(QStringLiteral("Fresh/existing"));
  QVERIFY(QDir().mkpath(root));
  QVERIFY(safeDestination(root.toStdWString(), false));
}

//! 全新安装：目标在一个权限宽松的父目录下。
//!
//! 非系统盘的 "Program Files" 从卷根继承 Authenticated Users 的写权限。
//! 这种情况下全新安装必须被接受，否则那些用户永远装不上。
void InstallRootAclTests::freshInstallAcceptsRootOnLooseParent()
{
  if (!m_haveTrustedBase)
    QSKIP("the ancestor of the install root is not owned by a trusted principal here");
  const auto parent = QDir(m_base).filePath(QStringLiteral("LooseParent"));
  QVERIFY(QDir().mkpath(parent));

  if (!grantWriteToAuthenticatedUsers(parent, FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | FILE_WRITE_DATA))
    QSKIP("the temporary directory does not allow changing its permissions");

  const auto root = QDir(parent).filePath(QStringLiteral("Product"));
  QVERIFY2(safeDestination(root.toStdWString(), false), "a fresh install refused a parent with an inherited grant");
}

//! 升级：安装根已经存在，是上一次安装留下的。
void InstallRootAclTests::upgradeAcceptsExistingRoot()
{
  if (!m_haveTrustedBase)
    QSKIP("the ancestor of the install root is not owned by a trusted principal here");
  const auto root = QDir(m_base).filePath(QStringLiteral("Upgrade/present"));
  QVERIFY(QDir().mkpath(root));
  QVERIFY(safeDestination(root.toStdWString(), true));
}

//! 升级：安装根不存在。升级必须复用旧目录，不能凭空造一个。
void InstallRootAclTests::upgradeRejectsMissingRoot()
{
  const auto root = QDir(m_base).filePath(QStringLiteral("Upgrade/absent"));
  QVERIFY(!safeDestination(root.toStdWString(), true));
}

//! 显式授予的写权限，两种情形都拒绝。
//!
//! 这是攻击者手动加的权限，不是卷的策略，因此没有后续动作会把它移除。
void InstallRootAclTests::explicitWriteGrantIsRefused()
{
  const auto parent = QDir(m_base).filePath(QStringLiteral("Explicit"));
  QVERIFY(QDir().mkpath(parent));

  if (!grantWriteToAuthenticatedUsers(parent, FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | FILE_WRITE_DATA))
    QSKIP("the temporary directory does not allow changing its permissions");

  const auto root = QDir(parent).filePath(QStringLiteral("Product"));
  QVERIFY2(!safeDestination(root.toStdWString(), false), "a fresh install accepted an explicitly writable parent");
  QVERIFY2(!safeDestination(root.toStdWString(), true), "an upgrade accepted an explicitly writable parent");
}

//! 路径里有重解析点（联接、符号链接）时拒绝。
void InstallRootAclTests::reparsePointIsRefused()
{
  const auto link = QDir(m_base).filePath(QStringLiteral("Link"));
  const auto target = QDir(m_base).filePath(QStringLiteral("Target"));
  QVERIFY(QDir().mkpath(target));
  // 目录符号链接需要 SeCreateSymbolicLinkPrivilege，普通用户可能没有。
  if (!CreateSymbolicLinkW(link.toStdWString().c_str(), target.toStdWString().c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY))
    QSKIP("symbolic links are not available to this user");
  QVERIFY(!safeDestination(QDir(link).filePath(QStringLiteral("Product")).toStdWString(), false));
}

} // namespace

QTEST_GUILESS_MAIN(InstallRootAclTests)
#include "InstallRootAclTests.moc"
