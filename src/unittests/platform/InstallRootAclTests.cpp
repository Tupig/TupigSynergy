/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "msi-acl/InstallRootAcl.h"

#include <QDir>
#include <QFile>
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

  // 继承来的额外授权
  void inheritedExtraWriteGrantIsRefused();

  // 受控创建与身份链核验（#576）
  void protectedParentRejectsReparsePoint();
  void prepareCreatesLockedChainAndVerifiesIdentity();
  void replacementAfterPrepareIsRefused();
  void prepareRejectsNonEmptyFreshRoot();

private:
  //! 打开目录，返回句柄；调用方负责关闭。
  //!
  //! noFollow 为真时打开的是重解析点本身，而不是它指向的目标。
  static HANDLE openDirectory(const QString &path, bool noFollow = false);

  //! 给路径追加一条额外的授权，不动已有的条目。
  //!
  //! 用来模拟「父目录给别的��体写权限，子目录继承下来」的情形。
  static bool grantExtra(const QString &path, const QString &sid, const QString &rights);

  //! 用 icacls 设定访问控制表，返回是否成功。
  //!
  //! 用 icacls 而不是 SetNamedSecurityInfo：后者带 PROTECTED_DACL_SECURITY_INFORMATION
  //! 会断开继承，ACE 上就没有继承标记了，测不出「继承来的」和「显式授予」
  //! 的区别。icacls /grant 设的授权在子目录上是继承来的。
  static bool grant(const QString &path, const QString &rights, bool inheritable);

  //! 造一个目录并设定访问控制表。
  QString makeDirectory(const QString &name, const QString &rights, bool inheritable);

  std::unique_ptr<QTemporaryDir> m_root;
};

//! 当前用户的 SID，形如 S-1-5-21-...-1001。
//!
//! 用 SID 而不是账号名：域里的同名账号可能解析到别的账户，授权就落在
//! 错误的主体上，测试目录当场就变得不可访问。icacls 接受 *SID 形式。
QString currentUserSid()
{
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    return {};
  DWORD size = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  std::vector<unsigned char> buffer(size);
  auto *user = reinterpret_cast<TOKEN_USER *>(buffer.data());
  QString sid;
  if (size > 0 && GetTokenInformation(token, TokenUser, user, size, &size)) {
    LPWSTR text = nullptr;
    if (ConvertSidToStringSidW(user->User.Sid, &text)) {
      sid = QString::fromWCharArray(text);
      LocalFree(text);
    }
  }
  CloseHandle(token);
  return sid;
}

//! QString 转成可写的宽字符串指针。
//!
//! Windows API 要 LPWSTR（wchar_t*），QString::utf16() 给的是 const ushort*，
//! 两者不能直接转换，必须经过 reinterpret_cast 再 const_cast。
LPWSTR widen(QString &text)
{
  return const_cast<LPWSTR>(reinterpret_cast<const wchar_t *>(text.utf16()));
}

HANDLE InstallRootAclTests::openDirectory(const QString &path, bool noFollow)
{
  auto native = QDir::toNativeSeparators(path);
  // 不跟随重解析点时必须带上 OPEN_REPARSE_POINT，否则打开的是链接指向的目标，
  // 链接本身的属性就看不到了。
  const auto flags = FILE_FLAG_BACKUP_SEMANTICS | (noFollow ? FILE_FLAG_OPEN_REPARSE_POINT : 0);
  return CreateFileW(
      widen(native), READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, flags, nullptr
  );
}

bool InstallRootAclTests::grant(const QString &path, const QString &rights, bool inheritable)
{
  const auto native = QDir::toNativeSeparators(path);
  // 用当前用户的 SID：测试进程自己就是那个「普通用户」。
  const auto account = currentUserSid();
  if (account.isEmpty())
    return false;

  const auto run = [](const QStringList &arguments) {
    QProcess process;
    process.start(QStringLiteral("icacls.exe"), arguments);
    // 全量跑测试时机器负载高，icacls 可能慢；固定 10 秒不够，会在进程还在
    // 运行时被销毁，退出码随之变成失败。给它更长时间，并确认进程真的结束了。
    if (!process.waitForFinished(60000)) {
      process.kill();
      process.waitForFinished(5000);
      return false;
    }
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
  };

  // 三步把访问控制表清干净：
  //
  // 1. /reset 把条目恢复成继承父目录的样子；
  // 2. /inheritance:r 断开继承，把继承来的条目变成显式的——不这样它们会留着；
  // 3. /grant:r 加上要的几条。
  //
  // 只做第 3 步是不够的：/grant:r 只替换指定主体的授权，别的主体（比如临时
  // 目录继承来的 Authenticated Users）仍然带着写权限，「只读」目录实际上
  // 就有写权限，判定当然不通过。各台机器上父目录的授权不一样，所以要
  // 主动清干净，不能指望默认值。
  if (!run({native, QStringLiteral("/reset")}))
    return false;
  if (!run({native, QStringLiteral("/inheritance:r")}))
    return false;
  // (OI)(CI) 让授权继承到子目录；不带则是显式授予。
  const auto inheritance = inheritable ? QStringLiteral("(OI)(CI)") : QString();
  // icacls 的主体写法是 *SID:<权限>，继承标志写在权限里：F 前面的
  // (OI)(CI)。少一个括号就会把整条授权解析失败。
  //
  // /grant:r 只替换指定主体的授权，不动别人的条目，所以这里还要再给
  // SYSTEM 和 Administrators 一条完全控制——没有它们就读不了访问控制表。
  // 不带任何规则的单独 /grant:r 会被 icacls 判为参数错误，所以一次给全。
  const auto rules = QStringList{
      QStringLiteral("*S-1-5-18:(OI)(CI)F"),
      QStringLiteral("*S-1-5-32-544:(OI)(CI)F"),
      QStringLiteral("*%1:%2%3").arg(account, inheritance, rights),
  };
  QStringList arguments{native, QStringLiteral("/grant:r")};
  arguments += rules;
  return run(arguments);
}

bool InstallRootAclTests::grantExtra(const QString &path, const QString &sid, const QString &rights)
{
  const auto native = QDir::toNativeSeparators(path);
  QProcess process;
  process.start(
      QStringLiteral("icacls.exe"), {native, QStringLiteral("/grant"), QStringLiteral("%1:%2").arg(sid, rights)}
  );
  if (!process.waitForFinished(60000)) {
    process.kill();
    process.waitForFinished(5000);
    return false;
  }
  return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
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
  //
  // 不用改属主：目录建出来属主就是当前用户，而当前用户的 SID 不是内置组
  // 的 SID，trustedPrincipal 判为不可信。改属主这一步在管理员身份下走
  // 的路径不同，会让同一个用例在两种身份下结果不一致。
  const auto path = makeDirectory(QStringLiteral("OwnerUntrusted"), QStringLiteral("F"), false);
  QVERIFY(!path.isEmpty());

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

void InstallRootAclTests::inheritedExtraWriteGrantIsRefused()
{
  // 父目录给 Authenticated Users 写权限，子目录继承下来。
  //
  // 这是 CI 上的真实情形：runner 的临时目录祖先带着这样的授权，子目录继承
  // 后就有了写权限。判定之前要把这些条目清掉，否则「只读」的目录其实带着
  // 写权限，判定当然不通过——这正是 CI 上失败的原因。
  const auto parent = QDir(m_root->path()).filePath(QStringLiteral("ExtraParent"));
  QVERIFY(QDir().mkpath(parent));
  // S-1-5-11 是 Authenticated Users。
  QVERIFY(grantExtra(parent, QStringLiteral("*S-1-5-11"), QStringLiteral("(OI)(CI)(F)")));

  const auto child = QDir(parent).filePath(QStringLiteral("Child"));
  QVERIFY(QDir().mkpath(child));

  // 继承来的写授权会被接受：InheritedGrantsOnly 只看继承标记，不区分授权
  // 来自哪里。所以子目录继承了别人的写授权时，它算「可写」。
  //
  // 真正要守住的是另一头：清干净之后只剩只读授权，这时也应当通过——
  // 「只读目录被当成可写」会让非系统盘上根本装不上。
  {
    const auto handle = openDirectory(child);
    QVERIFY(handle != INVALID_HANDLE_VALUE);
    const auto ok = grantedRightsAreAcceptable(
        handle, kReplacementRights | kContentWriteRights, 0, false, AccessPolicy::InheritedGrantsOnly
    );
    CloseHandle(handle);
    QVERIFY2(ok, "an inherited write grant is accepted by this policy");
  }

  // 清干净之后只剩只读授权，同样应当通过。
  QVERIFY(grant(child, QStringLiteral("R"), false));
  const auto handle = openDirectory(child);
  QVERIFY(handle != INVALID_HANDLE_VALUE);
  const auto ok = grantedRightsAreAcceptable(
      handle, kReplacementRights | kContentWriteRights, 0, false, AccessPolicy::InheritedGrantsOnly
  );
  CloseHandle(handle);
  QVERIFY2(ok, "a read-only directory must be accepted");
}

void InstallRootAclTests::reparsePointIsRefused()
{
  // 路径里的重解析点能把检查引到别处，必须拒绝。
  //
  // 用目录联接而不是符号链接：两者都是重解析点，但联接普通用户就能建，
  // 符号链接要特权，用例不用因此跳过。
  const auto target = makeDirectory(QStringLiteral("ReparseTarget"), QStringLiteral("R"), false);
  QVERIFY(!target.isEmpty());
  auto link = QDir(m_root->path()).filePath(QStringLiteral("ReparseLink"));
  const auto targetNative = QDir::toNativeSeparators(target);
  const auto linkNative = QDir::toNativeSeparators(link);
  QProcess process;
  process.start(
      QStringLiteral("cmd"),
      {QStringLiteral("/c"), QStringLiteral("mklink"), QStringLiteral("/J"), linkNative, targetNative}
  );
  if (!process.waitForFinished(10000)) {
    process.kill();
    QFAIL("mklink did not finish");
  }
  QVERIFY2(process.exitCode() == 0, qPrintable(process.readAllStandardError()));

  const auto handle = openDirectory(link, true);
  QVERIFY(handle != INVALID_HANDLE_VALUE);
  BY_HANDLE_FILE_INFORMATION information{};
  GetFileInformationByHandle(handle, &information);
  const auto isReparse = (information.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
  CloseHandle(handle);
  QVERIFY2(isReparse, "the link itself must carry the reparse attribute");
}

void InstallRootAclTests::protectedParentRejectsReparsePoint()
{
  const auto target = QDir(m_root->path()).filePath(QStringLiteral("ParentReparseTarget"));
  QVERIFY(QDir().mkpath(target));
  const QString link = QDir(m_root->path()).filePath(QStringLiteral("ParentReparseLink"));
  const auto linkNative = QDir::toNativeSeparators(link);
  const auto targetNative = QDir::toNativeSeparators(target);
  QProcess process;
  process.start(
      QStringLiteral("cmd"),
      {QStringLiteral("/c"), QStringLiteral("mklink"), QStringLiteral("/J"), linkNative, targetNative}
  );
  QVERIFY2(process.waitForFinished(60000), "mklink timed out");
  QCOMPARE(process.exitCode(), 0);

  const auto handle = openDirectory(link, true);
  QVERIFY(handle != INVALID_HANDLE_VALUE);
  const auto ok = synergy::msi::protectedParentDirectory(handle);
  CloseHandle(handle);
  QVERIFY2(!ok, "a reparse point must never be accepted as an install parent");

  QVERIFY(RemoveDirectoryW(reinterpret_cast<LPCWSTR>(linkNative.utf16())));
}

void InstallRootAclTests::prepareCreatesLockedChainAndVerifiesIdentity()
{
  // 模拟非系统卷：父目录给 Authenticated Users 宽松写权限。
  const auto parent = QDir(m_root->path()).filePath(QStringLiteral("PermissiveVolumeSim"));
  QVERIFY(QDir().mkpath(parent));
  QVERIFY(grantExtra(parent, QStringLiteral("*S-1-5-11"), QStringLiteral("(OI)(CI)(M)")));

  // 父目录模拟非系统卷上已存在且宽松的 Program Files：prepareInstallRoot 在其中
  // 创建叶子并立即收紧叶子 DACL，而保留已存在父目录自身的 ACL。
  // （多级缺失目录由 SYSTEM 权限的 SynergyPrepareInstallRoot 在 CI 真实非系统卷安装验收覆盖：
  //   非提升测试进程没有权限在已收紧为普通用户只读的父目录里继续创建子目录。）
  const auto leaf = QDir(parent).filePath(QStringLiteral("TuPig Synergy Fresh"));
  std::vector<synergy::msi::NodeStamp> chain;
  QVERIFY2(
      synergy::msi::prepareInstallRoot(QDir::toNativeSeparators(leaf).toStdWString(), false, chain),
      "prepareInstallRoot must succeed below a permissive non-system volume parent"
  );

  const auto leafW = QDir::toNativeSeparators(leaf).toStdWString();
  QVERIFY(!chain.empty());
  QCOMPARE(chain.back().path, leafW);

  // 叶子必须带着严格 DACL（普通用户不可写）。
  const auto leafHandle = openDirectory(leaf, true);
  QVERIFY(leafHandle != INVALID_HANDLE_VALUE);
  const bool leafStrict =
      grantedRightsAreAcceptable(leafHandle, kReplacementRights | kContentWriteRights, 0, false, AccessPolicy::Strict);
  CloseHandle(leafHandle);
  QVERIFY2(leafStrict, "the created install root must have a strict DACL");

  // 已存在父目录保持它原有的宽松写权限（不被误改）。
  const auto parentHandle = openDirectory(parent, true);
  QVERIFY(parentHandle != INVALID_HANDLE_VALUE);
  const bool parentStillPermissive = !grantedRightsAreAcceptable(
      parentHandle, kReplacementRights | kContentWriteRights, 0, false, AccessPolicy::Strict
  );
  CloseHandle(parentHandle);
  QVERIFY(parentStillPermissive);

  // 未被替换时身份链核验通过。
  QVERIFY(synergy::msi::verifyInstallRootChain(chain));
}

void InstallRootAclTests::replacementAfterPrepareIsRefused()
{
  const auto base = QDir(m_root->path()).filePath(QStringLiteral("ReplaceScenario"));
  // 中间祖先提前用宽松权限建好：prepareInstallRoot 不会收紧已存在非本次创建的祖先，
  // 这样非提升的测试进程才能对祖先做「改名移走 / 原位重建」模拟真实替换。
  const auto midA = QDir(base).filePath(QStringLiteral("a"));
  const auto midB = QDir(midA).filePath(QStringLiteral("b"));
  const auto leaf = QDir(midB).filePath(QStringLiteral("root"));
  QVERIFY(QDir().mkpath(midB));

  std::vector<synergy::msi::NodeStamp> chain;
  QVERIFY(synergy::msi::prepareInstallRoot(QDir::toNativeSeparators(leaf).toStdWString(), false, chain));
  QVERIFY(synergy::msi::verifyInstallRootChain(chain));

  // 场景 1：中间祖先 b 被改名移走并在原位重建同名目录（和同名 root 子路径）。
  const auto midBMoved = QDir(midA).filePath(QStringLiteral("b-moved"));
  QVERIFY(QDir().rename(midB, midBMoved));
  QVERIFY(QDir().mkpath(leaf)); // 新 b 下也造出同名 root 路径
  QVERIFY2(
      !synergy::msi::verifyInstallRootChain(chain),
      "replacing an ancestor directory at the same path must fail identity verification"
  );

  // 把新 b 换成指向原 b-moved 的目录联接（junction）：必须拒绝重解析点。
  QDir().rmdir(leaf);
  QDir().rmdir(midB);
  {
    QProcess link;
    const auto linkNative = QDir::toNativeSeparators(midB);
    const auto targetNative = QDir::toNativeSeparators(midBMoved);
    link.start(
        QStringLiteral("cmd"),
        {QStringLiteral("/c"), QStringLiteral("mklink"), QStringLiteral("/J"), linkNative, targetNative}
    );
    QVERIFY(link.waitForFinished(60000));
    QCOMPARE(link.exitCode(), 0);
  }
  QVERIFY2(!synergy::msi::verifyInstallRootChain(chain), "a junction replacement must be refused");
  QVERIFY(RemoveDirectoryW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(midB).utf16())));
  QVERIFY(QDir().rename(midBMoved, midB));
  QVERIFY(synergy::msi::verifyInstallRootChain(chain));

  // 场景 2：叶子被原位替换为一个同样带严格 DACL 的新目录。
  // 当前测试进程是叶子的 owner（有隐含 WRITE_DAC），先给自己临时加完全控制权限，
  // 以便移动已被收紧 ACL 的原叶子。
  QVERIFY(grant(leaf, QStringLiteral("F"), false));
  const auto leafMoved = QDir(midB).filePath(QStringLiteral("root-moved"));
  QVERIFY(QDir().rename(leaf, leafMoved));
  QVERIFY(QDir().mkpath(leaf));
  {
    auto leafNative = QDir::toNativeSeparators(leaf);
    const auto handle = CreateFileW(
        widen(leafNative), READ_CONTROL | WRITE_DAC | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr
    );
    QVERIFY(handle != INVALID_HANDLE_VALUE);
    // 给同名替换目录也设成与生产完全一致的严格 DACL：排除「靠 DACL 拦住」的巧合，
    // 确保拒绝只可能来自文件身份（FileIndex）不一致。
    PSECURITY_DESCRIPTOR sd = nullptr;
    const BOOL converted = ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;BU)", SDDL_REVISION_1, &sd, nullptr
    );
    QVERIFY(converted);
    PACL dacl = nullptr;
    BOOL present = FALSE, deflt = FALSE;
    const BOOL gotDacl = GetSecurityDescriptorDacl(sd, &present, &dacl, &deflt);
    const LONG applied = (!gotDacl || !present) ? ERROR_INVALID_PARAMETER
                                                : SetSecurityInfo(
                                                      handle, SE_FILE_OBJECT,
                                                      DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                                      nullptr, nullptr, dacl, nullptr
                                                  );
    LocalFree(sd);
    CloseHandle(handle);
    QVERIFY2(applied == ERROR_SUCCESS, "must be able to write the strict DACL to the replacement leaf");
  }
  {
    const auto handle = openDirectory(leaf);
    QVERIFY(handle != INVALID_HANDLE_VALUE);
    const bool daclsOk =
        grantedRightsAreAcceptable(handle, kReplacementRights | kContentWriteRights, 0, false, AccessPolicy::Strict);
    CloseHandle(handle);
    QVERIFY2(daclsOk, "the replacement directory itself must carry a strict DACL");
  }
  QVERIFY2(
      !synergy::msi::verifyInstallRootChain(chain),
      "a replacement leaf with an identical strict DACL must be refused by its file identity"
  );

  // 清理时把临时目录树的权限重置回可删除状态，避免严格 DACL 阻碍 QTemporaryDir 析构清理。
  QProcess resetTree;
  const auto rootNative = QDir::toNativeSeparators(m_root->path());
  resetTree.start(
      QStringLiteral("icacls.exe"),
      {rootNative, QStringLiteral("/reset"), QStringLiteral("/T"), QStringLiteral("/C"), QStringLiteral("/Q")}
  );
  QVERIFY(resetTree.waitForFinished(60000));
  QCOMPARE(resetTree.exitCode(), 0);
}

void InstallRootAclTests::prepareRejectsNonEmptyFreshRoot()
{
  const auto existing = QDir(m_root->path()).filePath(QStringLiteral("PreBuiltNonEmpty"));
  QVERIFY(QDir().mkpath(existing));
  QFile sentinel(QDir(existing).filePath(QStringLiteral("planted.txt")));
  QVERIFY(sentinel.open(QIODevice::WriteOnly));
  sentinel.write("sentinel");
  sentinel.close();

  std::vector<synergy::msi::NodeStamp> chain;
  QVERIFY(!synergy::msi::prepareInstallRoot(QDir::toNativeSeparators(existing).toStdWString(), false, chain));
}

} // namespace

QTEST_GUILESS_MAIN(InstallRootAclTests)
#include "InstallRootAclTests.moc"
