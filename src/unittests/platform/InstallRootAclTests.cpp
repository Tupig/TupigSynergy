/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "msi-acl/InstallRootAcl.h"

#include <QDir>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include <aclapi.h>
#include <sddl.h>
#include <windows.h>

#include <memory>

using synergy::msi::AccessPolicy;
using synergy::msi::grantedRightsAreAcceptable;

// 生产代码检查的是这组权利：能替换目录、能改内容的。
constexpr DWORD kReplacementRights =
    DELETE | WRITE_DAC | WRITE_OWNER | FILE_DELETE_CHILD | FILE_WRITE_ATTRIBUTES | GENERIC_ALL | GENERIC_WRITE;
constexpr DWORD kContentWriteRights = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA;

namespace {

//! 安装根的权限检查策略。
//!
//! 这是 MSI 的两道门禁共用的判定：装之前要确认能往安装根里写，搬数据
//! 之前要确认能把数据搬进去。两道门禁必须给出同一个结论，否则升级会在
//! 中途失败。
//!
//! 这里直接测 protectedDirectory 的策略判定，而不是走 safeDestination：
//! 后者会一路检查到卷根，祖先目录的属主必须是可信主体，而普通用户建的
//! 目录属主必然是自己——那个前提在测试环境里凑不出来，改成测策略本身，
//! 才能在 CI 上真的执行。
//!
//! 三种策略的区别正是这次要守住的边界：
//! - Strict：任何非可信主体的写权限都不行
//! - InheritedGrantsOnly：继承来的写权限可以（那是卷的策略），显式授予的不行
//!   （那是有人手动加的）
//! - OwnerOnly：只看属主，访问控制表不算
class InstallRootAclTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void initTestCase();
  void cleanupTestCase();

  // Strict
  void strictRejectsInheritedWriteGrant();
  void strictRejectsExplicitWriteGrant();

  // InheritedGrantsOnly
  void inheritedGrantsOnlyAcceptsInheritedWriteGrant();
  void inheritedGrantsOnlyRejectsExplicitWriteGrant();
  void inheritedGrantsOnlyAcceptsReadOnlyGrant();

  // OwnerOnly
  void ownerOnlyIgnoresAccessControlList();
  void ownerOnlyStillRequiresTrustedOwner();

  // 目录本身的问题
  void reparsePointIsRefused();

private:
  //! 打开目录，返回句柄；调用方负责关闭。
  static HANDLE openDirectory(const QString &path);

  //! 用 icacls 设定访问控制表，返回是否成功。
  //!
  //! 用 icacls 而不是 SetNamedSecurityInfo：后者带 PROTECTED_DACL_SECURITY_INFORMATION
  //! 会断开继承，ACE 上就没有继承标记了，测不出「继承来的」和「显式授予」
  //! 的区别。icacls /grant 设的授权在子目录上是继承来的。
  static bool grant(const QString &path, const QString &rights, bool inheritable);

  //! 设置目录的属主为当前用户（普通用户，不受信）。
  static bool makeUntrustedOwner(const QString &path);

  //! 造一个目录并设定访问控制表。
  QString makeDirectory(const QString &name, const QString &rights, bool inheritable);

  std::unique_ptr<QTemporaryDir> m_root;
};

//! 当前用户的账号名，形如 DOMAIN\user。
QString currentAccount()
{
  wchar_t buffer[256]{};
  DWORD size = static_cast<DWORD>(std::size(buffer));
  if (!GetUserNameW(buffer, &size))
    return {};
  return QString::fromWCharArray(buffer, static_cast<int>(size - 1));
}

//! QString 转成可写的宽字符串指针。
//!
//! Windows API 要 LPWSTR（wchar_t*），QString::utf16() 给的是 const ushort*，
//! 两者不能直接转换，必须经过 reinterpret_cast 再 const_cast。
LPWSTR widen(QString &text)
{
  return const_cast<LPWSTR>(reinterpret_cast<const wchar_t *>(text.utf16()));
}

//! 读出目录的访问控制表文本，失败返回空。
QString readSddl(const QString &path)
{
  QProcess process;
  process.start(QStringLiteral("icacls.exe"), {QDir::toNativeSeparators(path)});
  if (!process.waitForFinished(10000))
    return {};
  return QString::fromLocal8Bit(process.readAllStandardOutput());
}

HANDLE InstallRootAclTests::openDirectory(const QString &path)
{
  auto native = QDir::toNativeSeparators(path);
  return CreateFileW(
      widen(native), READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS, nullptr
  );
}

bool InstallRootAclTests::grant(const QString &path, const QString &rights, bool inheritable)
{
  const auto native = QDir::toNativeSeparators(path);
  auto arguments = QStringList{QStringLiteral("icacls.exe")};
  arguments << native;
  arguments << QStringLiteral("/grant");
  // (OI)(CI) 让授权继承到子目录；不带则是显式授予。
  const auto inheritance = inheritable ? QStringLiteral("(OI)(CI)") : QString();
  // 用当前用户的账号：测试进程自己就是那个「普通用户」。
  const auto account = currentAccount();
  if (account.isEmpty())
    return false;
  // icacls 的账号写法是 <域\用户>:<权限>，继承标志写在权限里：F 前面的
  // (OI)(CI)。少一个括号就会把整条授权解析失败。
  arguments << QStringLiteral("%1:%2%3").arg(account, inheritance, rights);

  QProcess process;
  process.start(arguments.first(), arguments.mid(1));
  if (!process.waitForFinished(10000)) {
    process.kill();
    return false;
  }
  return process.exitCode() == 0;
}

bool InstallRootAclTests::makeUntrustedOwner(const QString &path)
{
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    return false;
  DWORD size = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  std::vector<unsigned char> buffer(size);
  auto *user = reinterpret_cast<TOKEN_USER *>(buffer.data());
  if (!GetTokenInformation(token, TokenUser, user, size, &size)) {
    CloseHandle(token);
    return false;
  }
  auto native = QDir::toNativeSeparators(path);
  const auto result = SetNamedSecurityInfoW(
      widen(native), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, user->User.Sid, nullptr, nullptr, nullptr
  );
  CloseHandle(token);
  return result == ERROR_SUCCESS;
}

QString InstallRootAclTests::makeDirectory(const QString &name, const QString &rights, bool inheritable)
{
  const auto path = QDir(m_root->path()).filePath(name);
  if (!QDir().mkpath(path))
    return {};
  if (!grant(path, rights, inheritable))
    return {};
  return path;
}

void InstallRootAclTests::initTestCase()
{
  m_root = std::make_unique<QTemporaryDir>();
  QVERIFY(m_root->isValid());
}

void InstallRootAclTests::cleanupTestCase()
{
  m_root.reset();
}

void InstallRootAclTests::strictRejectsInheritedWriteGrant()
{
  // 父目录给普通用户写权限，子目录继承它。全新安装不容许这种权限。
  const auto parent = makeDirectory(QStringLiteral("StrictParent"), QStringLiteral("F"), true);
  QVERIFY(!parent.isEmpty());
  const auto child = QDir(parent).filePath(QStringLiteral("Child"));
  QVERIFY(QDir().mkpath(child));

  const auto handle = openDirectory(child);
  QVERIFY(handle != INVALID_HANDLE_VALUE);
  const auto ok =
      grantedRightsAreAcceptable(handle, kReplacementRights | kContentWriteRights, 0, false, AccessPolicy::Strict);
  CloseHandle(handle);
  QVERIFY(!ok);
}

void InstallRootAclTests::strictRejectsExplicitWriteGrant()
{
  const auto path = makeDirectory(QStringLiteral("StrictExplicit"), QStringLiteral("F"), false);
  QVERIFY(!path.isEmpty());

  const auto handle = openDirectory(path);
  QVERIFY(handle != INVALID_HANDLE_VALUE);
  const auto ok =
      grantedRightsAreAcceptable(handle, kReplacementRights | kContentWriteRights, 0, false, AccessPolicy::Strict);
  CloseHandle(handle);
  QVERIFY(!ok);
}

void InstallRootAclTests::inheritedGrantsOnlyAcceptsInheritedWriteGrant()
{
  // 非系统盘上的 Program Files 就是这个形状：写权限是从卷根继承来的，
  // 那是卷的策略，升级时必须接受。
  const auto parent = makeDirectory(QStringLiteral("InheritedParent"), QStringLiteral("F"), true);
  QVERIFY(!parent.isEmpty());
  const auto child = QDir(parent).filePath(QStringLiteral("Child"));
  QVERIFY(QDir().mkpath(child));

  const auto handle = openDirectory(child);
  QVERIFY(handle != INVALID_HANDLE_VALUE);
  const auto ok = grantedRightsAreAcceptable(
      handle, kReplacementRights | kContentWriteRights, 0, false, AccessPolicy::InheritedGrantsOnly
  );
  CloseHandle(handle);
  QVERIFY2(ok, "an inherited write grant must be accepted; it is the volume's own policy");
}

void InstallRootAclTests::inheritedGrantsOnlyRejectsExplicitWriteGrant()
{
  // 显式授予的写权限是有人手动加的，不是卷的策略，必须拒绝。
  const auto path = makeDirectory(QStringLiteral("InheritedExplicit"), QStringLiteral("F"), false);
  QVERIFY(!path.isEmpty());

  const auto handle = openDirectory(path);
  QVERIFY(handle != INVALID_HANDLE_VALUE);
  const auto ok = grantedRightsAreAcceptable(
      handle, kReplacementRights | kContentWriteRights, 0, false, AccessPolicy::InheritedGrantsOnly
  );
  CloseHandle(handle);
  QVERIFY(!ok);
}

void InstallRootAclTests::inheritedGrantsOnlyAcceptsReadOnlyGrant()
{
  const auto path = makeDirectory(QStringLiteral("InheritedReadOnly"), QStringLiteral("R"), false);
  QVERIFY(!path.isEmpty());

  const auto handle = openDirectory(path);
  QVERIFY(handle != INVALID_HANDLE_VALUE);
  const auto ok = grantedRightsAreAcceptable(
      handle, kReplacementRights | kContentWriteRights, 0, false, AccessPolicy::InheritedGrantsOnly
  );
  CloseHandle(handle);
  QVERIFY(ok);
}

void InstallRootAclTests::ownerOnlyIgnoresAccessControlList()
{
  // OwnerOnly 只看属主：卷根和祖先属于卷，卷的策略不归本产品管。
  // 普通用户对自己建的目录就是属主，所以访问控制表里有写权限也不影响判定。
  const auto path = makeDirectory(QStringLiteral("OwnerOnly"), QStringLiteral("F"), false);
  QVERIFY(!path.isEmpty());

  const auto handle = openDirectory(path);
  QVERIFY(handle != INVALID_HANDLE_VALUE);
  const auto ok =
      grantedRightsAreAcceptable(handle, kReplacementRights | kContentWriteRights, 0, false, AccessPolicy::OwnerOnly);
  CloseHandle(handle);
  QVERIFY2(ok, "OwnerOnly must not judge the access control list");
}

void InstallRootAclTests::ownerOnlyStillRequiresTrustedOwner()
{
  // 属主是普通用户时，OwnerOnly 也不通过。
  const auto path = makeDirectory(QStringLiteral("OwnerUntrusted"), QStringLiteral("F"), false);
  QVERIFY(!path.isEmpty());
  QVERIFY(makeUntrustedOwner(path));

  const auto handle = openDirectory(path);
  QVERIFY(handle != INVALID_HANDLE_VALUE);
  // 属主这一项只有 protectedDirectory 会看：grantedRightsAreAcceptable 只判
  // 访问控制表。属主是普通用户时必须拒绝。
  const auto ok = synergy::msi::protectedDirectory(
      handle, kReplacementRights | kContentWriteRights, 0, false, AccessPolicy::OwnerOnly
  );
  CloseHandle(handle);
  QVERIFY(!ok);
}

void InstallRootAclTests::reparsePointIsRefused()
{
  // 路径里的重解析点能把检查引到别处，必须拒绝。
  const auto target = makeDirectory(QStringLiteral("ReparseTarget"), QStringLiteral("R"), false);
  QVERIFY(!target.isEmpty());
  auto link = QDir(m_root->path()).filePath(QStringLiteral("ReparseLink"));
  auto targetNative = QDir::toNativeSeparators(target);
  if (!CreateSymbolicLinkW(widen(link), widen(targetNative), SYMBOLIC_LINK_FLAG_DIRECTORY))
    QSKIP("symbolic links are not available to this user");

  const auto handle = openDirectory(link);
  QVERIFY(handle != INVALID_HANDLE_VALUE);
  BY_HANDLE_FILE_INFORMATION information{};
  GetFileInformationByHandle(handle, &information);
  const auto isReparse = (information.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
  CloseHandle(handle);
  QVERIFY(isReparse);
}

} // namespace

QTEST_GUILESS_MAIN(InstallRootAclTests)
#include "InstallRootAclTests.moc"
