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

  //! 把路径每一级的属主打进日志。
  static void reportAncestors(const QString &root);

  QString m_base;
  //! 祖先是否由可信主体拥有。没有时需要它的用例各自跳过。
  bool m_haveTrustedBase = false;
};

void InstallRootAclTests::initTestCase()
{
  // safeDestination 从卷根往下逐级检查祖先：每一级要么属主可信，要么整条链
  // 都是继承来的写权限。
  //
  // 常见的临时目录不行：%TEMP% 通常在 C:\Users\<名字>\AppData\Local\Temp 下，
  // 那一串的属主都是当前用户（普通用户，trustedPrincipal 不认），放在那里必然
  // 被拒，测的就不是被测逻辑了。
  //
  // C:\Windows\Temp 也不行：它的 ACL 显式给了 Everyone 完全控制，那是显式
  // 授予而不是继承来的，按策略要拒绝。
  //
  // C:\Program Files 才是真实安装的形状：属主是 TrustedInstaller，ACL 里
  // 普通用户只有只读。建目录需要管理员权限，所以这台机器建不出来时，需要
  // 可信祖先的用例各自跳过。
  m_base = QStringLiteral("C:/Program Files/TuPigInstallRootAclTests");
  QDir(m_base).removeRecursively();
  if (!QDir().mkpath(m_base)) {
    m_haveTrustedBase = false;
    m_base = QDir(QDir::tempPath()).filePath(QStringLiteral("TuPigInstallRootAclTests"));
    QDir(m_base).removeRecursively();
    QDir().mkpath(m_base);
    return;
  }
  m_haveTrustedBase = true;
}

void InstallRootAclTests::cleanupTestCase()
{
  // 只删测试建的目录，不动 C:\Windows\Temp 本身。
  for (const auto &name :
       {QStringLiteral("TuPigAclTest-Fresh-Missing"), QStringLiteral("TuPigAclTest-Fresh-Existing"),
        QStringLiteral("TuPigAclTest-LooseParent"), QStringLiteral("TuPigAclTest-Upgrade-Present"),
        QStringLiteral("TuPigAclTest-Upgrade-Absent")}) {
    QDir(QDir(m_base).filePath(name)).removeRecursively();
  }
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
  const auto root = QDir(m_base).filePath(QStringLiteral("TuPigAclTest-Fresh-Missing"));
  QVERIFY(safeDestination(root.toStdWString(), false));
}

//! 全新安装：用户先建好了一个空目录。
void InstallRootAclTests::freshInstallAcceptsEmptyExistingRoot()
{
  if (!m_haveTrustedBase)
    QSKIP("the ancestor of the install root is not owned by a trusted principal here");
  const auto root = QDir(m_base).filePath(QStringLiteral("TuPigAclTest-Fresh-Existing"));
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
  const auto parent = QDir(m_base).filePath(QStringLiteral("TuPigAclTest-LooseParent"));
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
  const auto root = QDir(m_base).filePath(QStringLiteral("TuPigAclTest-Upgrade-Present"));
  QVERIFY(QDir().mkpath(root));
  QVERIFY(safeDestination(root.toStdWString(), true));
}

//! 升级：安装根不存在。升级必须复用旧目录，不能凭空造一个。
void InstallRootAclTests::upgradeRejectsMissingRoot()
{
  const auto root = QDir(m_base).filePath(QStringLiteral("TuPigAclTest-Upgrade-Absent"));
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
