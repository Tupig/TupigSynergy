/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */
#include "base/FinalAction.h"
#include "platform/win32/WindowsInstalledLogs.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSet>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <vector>

namespace {

const auto kFixturePrefix = QStringLiteral("tupig-installed-logs-");
const auto kFixtureOwner = QStringLiteral(".test-owner");
const auto kMarker = QStringLiteral("synergy.install");
const auto kSystemSid = QStringLiteral("S-1-5-18");
const auto kAdministratorsSid = QStringLiteral("S-1-5-32-544");

QString sidString(PSID sid)
{
  LPWSTR text = nullptr;
  if (!sid || !ConvertSidToStringSidW(sid, &text)) {
    return {};
  }
  const auto freeText = synergy::finally([&] { LocalFree(text); });
  return QString::fromWCharArray(text);
}

QString currentUserSid()
{
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    return {};
  }
  const auto close = synergy::finally([&] { CloseHandle(token); });
  DWORD size = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  if (!size) {
    return {};
  }
  std::vector<std::byte> buffer(size);
  return GetTokenInformation(token, TokenUser, buffer.data(), size, &size)
             ? sidString(reinterpret_cast<const TOKEN_USER *>(buffer.data())->User.Sid)
             : QString();
}

bool samePath(const QString &left, const QString &right)
{
  return !left.isEmpty() && !right.isEmpty() &&
         QDir::cleanPath(left).compare(QDir::cleanPath(right), Qt::CaseInsensitive) == 0;
}

bool plainOrMissing(const QString &path)
{
  const auto native = QDir::toNativeSeparators(path).toStdWString();
  const auto attrs = GetFileAttributesW(native.c_str());
  if (attrs == INVALID_FILE_ATTRIBUTES) {
    const auto error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
  }
  return (attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
}

QString localTempRoot()
{
  const auto path = QDir::cleanPath(QDir::fromNativeSeparators(QDir::tempPath()));
  if (path.size() <= 3 || !path[0].isLetter() || path[1] != u':' || path[2] != u'/') {
    return {};
  }
  const auto volume = QDir::toNativeSeparators(path.first(3)).toStdWString();
  if (GetDriveTypeW(volume.c_str()) != DRIVE_FIXED) {
    return {};
  }
  // Check each ancestor before accessing a descendant. A reparse point can redirect
  // even a fixed-drive path to another user profile or a remote filesystem.
  QString componentPath = path.first(3);
  for (const auto &part : path.sliced(3).split(u'/', Qt::SkipEmptyParts)) {
    componentPath = QDir(componentPath).filePath(part);
    const auto native = QDir::toNativeSeparators(componentPath).toStdWString();
    const auto attrs = GetFileAttributesW(native.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
      return {};
    }
  }
  return path;
}

bool writeFixtureFile(const QString &path, const QByteArray &data)
{
  QFile file(path);
  return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(data) == data.size() && file.flush();
}

QByteArray readFile(const QString &path)
{
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool validFixtureChild(const QString &rootPath, const QByteArray &owner)
{
  const QFileInfo root(rootPath);
  if (owner.isEmpty() || rootPath != QDir::cleanPath(rootPath) || !root.fileName().startsWith(kFixturePrefix) ||
      !samePath(root.dir().absolutePath(), localTempRoot()) || !plainOrMissing(rootPath) || !root.isDir() ||
      !samePath(root.canonicalFilePath(), rootPath)) {
    return false;
  }

  const QFileInfo image(QCoreApplication::applicationFilePath());
  const auto rootDir = QDir(rootPath);
  const auto bin = rootDir.filePath(QStringLiteral("bin"));
  const auto outer = rootDir.filePath(QStringLiteral("outside"));
  if ((!samePath(image.absolutePath(), bin) && !samePath(image.absolutePath(), outer)) ||
      !plainOrMissing(image.absolutePath()) || !plainOrMissing(image.absoluteFilePath()) || !image.isFile() ||
      !samePath(image.canonicalFilePath(), image.absoluteFilePath()) || !plainOrMissing(bin) ||
      !plainOrMissing(rootDir.filePath(kFixtureOwner)) || readFile(rootDir.filePath(kFixtureOwner)) != owner ||
      !plainOrMissing(QDir(bin).filePath(kMarker)) || !plainOrMissing(rootDir.filePath(QStringLiteral("logs")))) {
    return false;
  }
  const auto sid = currentUserSid();
  if (sid.isEmpty())
    return false;
  const QStringList branches{
      QStringLiteral("logs/accounts"), QStringLiteral("logs/server"), QStringLiteral("logs/client")
  };
  for (const auto &branch : branches) {
    if (!plainOrMissing(rootDir.filePath(branch)) || !plainOrMissing(rootDir.filePath(branch + u'/' + sid)))
      return false;
  }
  return true;
}

int runChild(const QStringList &args)
{
  if (args.size() != 5 || !validFixtureChild(args[2], args[3].toLatin1())) {
    return EXIT_FAILURE;
  }
  QByteArray result;
  if (args[4] == QStringLiteral("layout")) {
    result = synergy::platform::isWindowsMsiLayout() ? "yes" : "no";
  } else if (args[4] == QStringLiteral("account")) {
    result = synergy::platform::windowsInstalledLogDirectory(false).toUtf8();
  } else if (args[4] == QStringLiteral("server") || args[4] == QStringLiteral("client")) {
    result = synergy::platform::windowsInstalledCoreLogDirectory(args[4] == QStringLiteral("server")).toUtf8();
  } else {
    return EXIT_FAILURE;
  }
  return std::fwrite(result.constData(), 1, static_cast<size_t>(result.size()), stdout) ==
                 static_cast<size_t>(result.size())
             ? EXIT_SUCCESS
             : EXIT_FAILURE;
}

struct DirectorySecurity
{
  QString owner;
  QString descriptor;
  bool protectedAcl = false;
  QSet<QString> fullAccessTrustees;
};

std::optional<DirectorySecurity> readDirectorySecurity(const QString &path)
{
  auto native = QDir::toNativeSeparators(path).toStdWString();
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  PSID owner = nullptr;
  PACL acl = nullptr;
  constexpr auto info = OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
  if (GetNamedSecurityInfoW(native.data(), SE_FILE_OBJECT, info, &owner, nullptr, &acl, nullptr, &descriptor) !=
      ERROR_SUCCESS) {
    return std::nullopt;
  }
  const auto freeDescriptor = synergy::finally([&] { LocalFree(descriptor); });
  SECURITY_DESCRIPTOR_CONTROL control = 0;
  DWORD revision = 0;
  LPWSTR text = nullptr;
  if (!acl || !GetSecurityDescriptorControl(descriptor, &control, &revision) ||
      !ConvertSecurityDescriptorToStringSecurityDescriptorW(descriptor, SDDL_REVISION_1, info, &text, nullptr)) {
    return std::nullopt;
  }
  const auto freeText = synergy::finally([&] { LocalFree(text); });
  DirectorySecurity result{sidString(owner), QString::fromWCharArray(text), (control & SE_DACL_PROTECTED) != 0, {}};
  for (DWORD index = 0; index < acl->AceCount; ++index) {
    void *entry = nullptr;
    if (!GetAce(acl, index, &entry)) {
      return std::nullopt;
    }
    const auto *ace = static_cast<const ACCESS_ALLOWED_ACE *>(entry);
    constexpr BYTE flags = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;
    if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || ace->Header.AceFlags != flags ||
        ace->Mask != FILE_ALL_ACCESS) {
      return std::nullopt;
    }
    result.fullAccessTrustees.insert(sidString(const_cast<DWORD *>(&ace->SidStart)));
  }
  return result;
}

bool createOwnedAccountDirectory(const QString &path, const QString &sid)
{
  const auto native = QDir::toNativeSeparators(path).toStdWString();
  const auto sddl = QStringLiteral("O:%1D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;%1)").arg(sid).toStdWString();
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) {
    return false;
  }
  const auto freeDescriptor = synergy::finally([&] { LocalFree(descriptor); });
  SECURITY_ATTRIBUTES security{sizeof(security), descriptor, FALSE};
  return CreateDirectoryW(native.c_str(), &security);
}

class Fixture
{
public:
  bool initialize(const QString &imageDirectory = QStringLiteral("bin"))
  {
    const auto temp = localTempRoot();
    if (temp.isEmpty()) {
      return false;
    }
    m_temp.emplace(QDir(temp).filePath(kFixturePrefix + QStringLiteral("XXXXXX")));
    if (!m_temp->isValid() || !plainOrMissing(m_temp->path())) {
      return false;
    }
    m_rootPath = QFileInfo(m_temp->path()).canonicalFilePath();
    if (m_rootPath.isEmpty() || !samePath(QFileInfo(m_rootPath).dir().absolutePath(), temp)) {
      return false;
    }
    const auto root = dir();
    if (!root.mkdir(imageDirectory) || !writeFixtureFile(root.filePath(kFixtureOwner), m_owner)) {
      return false;
    }
    m_child = root.filePath(imageDirectory + QStringLiteral("/WindowsInstalledLogsFixture.exe"));
    return QFile::copy(QCoreApplication::applicationFilePath(), m_child);
  }

  QDir dir() const
  {
    return QDir(m_rootPath);
  }

  std::optional<QByteArray> run(const QString &operation) const
  {
    QProcess child;
    child.setWorkingDirectory(dir().absolutePath());
    auto environment = QProcessEnvironment::systemEnvironment();
    const auto runtimeDirectory = QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
    environment.insert(
        QStringLiteral("PATH"), runtimeDirectory + QDir::listSeparator() + environment.value(QStringLiteral("PATH"))
    );
    child.setProcessEnvironment(environment);
    child.start(
        m_child,
        {QStringLiteral("--installed-logs-fixture"), dir().absolutePath(), QString::fromLatin1(m_owner), operation}
    );
    if (!child.waitForStarted(5000)) {
      return std::nullopt;
    }
    if (!child.waitForFinished(5000)) {
      child.kill();
      child.waitForFinished(5000);
      return std::nullopt;
    }
    if (child.exitStatus() != QProcess::NormalExit || child.exitCode() != EXIT_SUCCESS) {
      return std::nullopt;
    }
    return child.readAllStandardOutput();
  }

private:
  std::optional<QTemporaryDir> m_temp;
  QString m_rootPath;
  QString m_child;
  QByteArray m_owner = QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
};

} // namespace

class WindowsInstalledLogsTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void checksLayoutMarker();
  void rejectsExecutableOutsideBin();
  void ignoresMissingLogDirectories();
  void createsPrivateCurrentAccountDirectory();
  void separatesCoreRoleDirectories();
  void reusesOwnedDirectoryWithoutChangingIt();
};

void WindowsInstalledLogsTests::checksLayoutMarker()
{
  Fixture fixture;
  QVERIFY(fixture.initialize());
  const auto root = fixture.dir();
  const auto marker = root.filePath(QStringLiteral("bin/") + kMarker);

  for (const auto markerIsDirectory : {false, true}) {
    if (markerIsDirectory) {
      QVERIFY(root.mkdir(QStringLiteral("bin/") + kMarker));
    }
    const auto layout = fixture.run(QStringLiteral("layout"));
    QVERIFY2(layout.has_value(), "Relocated Windows Qt Core fixture failed to start or rejected its temporary root");
    QCOMPARE(*layout, QByteArray("no"));
    const auto account = fixture.run(QStringLiteral("account"));
    QVERIFY(account.has_value());
    QVERIFY(account->isEmpty());
    QVERIFY(!root.exists(QStringLiteral("logs")));
  }
  QVERIFY(root.rmdir(QStringLiteral("bin/") + kMarker));
  QVERIFY(writeFixtureFile(marker, "marker"));
  const auto layout = fixture.run(QStringLiteral("layout"));
  QVERIFY(layout.has_value());
  QCOMPARE(*layout, QByteArray("yes"));
}

void WindowsInstalledLogsTests::rejectsExecutableOutsideBin()
{
  Fixture fixture;
  QVERIFY(fixture.initialize(QStringLiteral("outside")));
  const auto root = fixture.dir();
  QVERIFY(writeFixtureFile(root.filePath(QStringLiteral("outside/") + kMarker), "marker"));
  const auto layout = fixture.run(QStringLiteral("layout"));
  QVERIFY(layout.has_value());
  QCOMPARE(*layout, QByteArray("no"));
  const auto account = fixture.run(QStringLiteral("account"));
  QVERIFY(account.has_value());
  QVERIFY(account->isEmpty());
  QVERIFY(!root.exists(QStringLiteral("logs")));
}

void WindowsInstalledLogsTests::ignoresMissingLogDirectories()
{
  Fixture fixture;
  QVERIFY(fixture.initialize());
  const auto root = fixture.dir();
  QVERIFY(writeFixtureFile(root.filePath(QStringLiteral("bin/") + kMarker), "marker"));
  const auto absentLogs = fixture.run(QStringLiteral("account"));
  QVERIFY(absentLogs.has_value());
  QVERIFY(absentLogs->isEmpty());
  QVERIFY(!root.exists(QStringLiteral("logs")));

  QVERIFY(root.mkpath(QStringLiteral("logs/sibling")));
  const auto sentinel = root.filePath(QStringLiteral("logs/sibling/sentinel"));
  QVERIFY(writeFixtureFile(sentinel, "existing"));
  const auto absentAccounts = fixture.run(QStringLiteral("account"));
  QVERIFY(absentAccounts.has_value());
  QVERIFY(absentAccounts->isEmpty());
  QVERIFY(!root.exists(QStringLiteral("logs/accounts")));
  QCOMPARE(readFile(sentinel), QByteArray("existing"));
}

void WindowsInstalledLogsTests::createsPrivateCurrentAccountDirectory()
{
  Fixture fixture;
  QVERIFY(fixture.initialize());
  const auto root = fixture.dir();
  QVERIFY(writeFixtureFile(root.filePath(QStringLiteral("bin/") + kMarker), "marker"));
  QVERIFY(root.mkpath(QStringLiteral("logs/accounts")));
  const auto sid = currentUserSid();
  QVERIFY(!sid.isEmpty());
  const auto account = root.filePath(QStringLiteral("logs/accounts/") + sid);

  QVERIFY(!QFileInfo::exists(account));
  const auto created = fixture.run(QStringLiteral("account"));
  QVERIFY(created.has_value());
  QVERIFY(samePath(QString::fromUtf8(*created), account));
  QCOMPARE(
      QDir(root.filePath(QStringLiteral("logs/accounts"))).entryList(QDir::Dirs | QDir::NoDotAndDotDot),
      QStringList{sid}
  );
  const auto security = readDirectorySecurity(account);
  QVERIFY(security.has_value());
  QVERIFY(security->protectedAcl);
  const QSet<QString> expectedTrustees{kSystemSid, kAdministratorsSid, sid};
  QCOMPARE(security->fullAccessTrustees, expectedTrustees);
  QVERIFY(expectedTrustees.contains(security->owner));
}

void WindowsInstalledLogsTests::separatesCoreRoleDirectories()
{
  Fixture fixture;
  QVERIFY(fixture.initialize());
  const auto root = fixture.dir();
  QVERIFY(writeFixtureFile(root.filePath(QStringLiteral("bin/") + kMarker), "marker"));
  const auto sid = currentUserSid();
  QVERIFY(!sid.isEmpty());

  for (const auto &role : {QStringLiteral("server"), QStringLiteral("client")}) {
    const auto branch = QStringLiteral("logs/") + role;
    const auto missing = fixture.run(role);
    QVERIFY(missing.has_value());
    QVERIFY(missing->isEmpty());
    QVERIFY(root.mkpath(branch));
    const auto created = fixture.run(role);
    QVERIFY(created.has_value());
    const auto expected = root.filePath(branch + u'/' + sid);
    QVERIFY(samePath(QString::fromUtf8(*created), expected));
    const auto security = readDirectorySecurity(expected);
    QVERIFY(security.has_value());
    QVERIFY(security->protectedAcl);
    const QSet<QString> expectedTrustees{kSystemSid, kAdministratorsSid, sid};
    QCOMPARE(security->fullAccessTrustees, expectedTrustees);
  }
  QVERIFY(!root.exists(QStringLiteral("logs/accounts")));
  QVERIFY(!root.exists(QStringLiteral("logs/service")));
}

void WindowsInstalledLogsTests::reusesOwnedDirectoryWithoutChangingIt()
{
  Fixture fixture;
  QVERIFY(fixture.initialize());
  const auto root = fixture.dir();
  QVERIFY(writeFixtureFile(root.filePath(QStringLiteral("bin/") + kMarker), "marker"));
  QVERIFY(root.mkpath(QStringLiteral("logs/accounts")));
  const auto sid = currentUserSid();
  QVERIFY(!sid.isEmpty());
  if (sid == kSystemSid || sid == kAdministratorsSid) {
    QSKIP("Current SID cannot exercise personal ownership; use the Windows runner's ordinary account");
  }
  const auto account = root.filePath(QStringLiteral("logs/accounts/") + sid);
  QVERIFY(createOwnedAccountDirectory(account, sid));
  const auto sentinel = QDir(account).filePath(QStringLiteral("sentinel"));
  QVERIFY(writeFixtureFile(sentinel, "preserve"));
  const auto before = readDirectorySecurity(account);
  QVERIFY(before.has_value());
  QCOMPARE(before->owner, sid);

  const auto existing = fixture.run(QStringLiteral("account"));
  QVERIFY(existing.has_value());
  QVERIFY(samePath(QString::fromUtf8(*existing), account));
  const auto after = readDirectorySecurity(account);
  QVERIFY(after.has_value());
  QCOMPARE(after->owner, sid);
  QCOMPARE(after->descriptor, before->descriptor);
  QCOMPARE(readFile(sentinel), QByteArray("preserve"));
}

int main(int argc, char **argv)
{
  QCoreApplication application(argc, argv);
  const auto args = application.arguments();
  if (args.value(1) == QStringLiteral("--installed-logs-fixture")) {
    return runChild(args);
  }
  WindowsInstalledLogsTests test;
  return QTest::qExec(&test, argc, argv);
}

#include "WindowsInstalledLogsTests.moc"
