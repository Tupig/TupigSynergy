/* SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <bcrypt.h>
#include <lm.h>
#include <sddl.h>

#include <array>
#include <cerrno>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using Path = std::filesystem::path;

bool isInstalledLayout(const Path &root)
{
  if (!root.is_absolute() || root == root.root_path())
    return false;
  const DWORD marker = GetFileAttributesW((root / L"bin" / L"synergy.install").c_str());
  return marker != INVALID_FILE_ATTRIBUTES && !(marker & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

bool rollbackServiceStatus(SERVICE_STATUS_PROCESS &status)
{
  const auto manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!manager)
    return false;
  const auto service = OpenServiceW(manager, L"TuPig Synergy", SERVICE_QUERY_STATUS);
  DWORD size = 0;
  const bool queried = service && QueryServiceStatusEx(
                                      service, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE *>(&status),
                                      static_cast<DWORD>(sizeof(status)), &size
                                  );
  if (service)
    CloseServiceHandle(service);
  CloseServiceHandle(manager);
  return queried;
}

bool processExited(const wchar_t *text)
{
  const std::wstring_view argument(text);
  if (argument.empty() || argument.find_first_not_of(L"0123456789") != std::wstring_view::npos)
    return false;
  errno = 0;
  const auto pid = std::wcstoul(text, nullptr, 10);
  if (errno || pid == 0)
    return false;
  const auto process = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (!process)
    return GetLastError() == ERROR_INVALID_PARAMETER;
  const bool exited = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
  CloseHandle(process);
  return exited;
}

int rollbackServiceProbe(int argc, wchar_t **argv, const Path &root, std::wstring_view mode)
{
  if (!isInstalledLayout(root) || root.filename() != L"TuPig Synergy MSI Partial Stage Rollback Test")
    return 1;
  SERVICE_STATUS_PROCESS status{};
  if (!rollbackServiceStatus(status))
    return 1;
  if (mode == L"--rollback-service-stopped") {
    return argc == 4 && status.dwCurrentState == SERVICE_STOPPED && status.dwProcessId == 0 && processExited(argv[3])
               ? 0
               : 1;
  }
  if (argc != 3 || status.dwCurrentState != SERVICE_RUNNING || status.dwProcessId == 0)
    return 1;
  // The batch caller retains this value privately to check process identity.
  std::printf("%lu\n", status.dwProcessId);
  return 0;
}

bool expectTokenMembership(HANDLE token, const char *label, WELL_KNOWN_SID_TYPE type, bool expected)
{
  alignas(DWORD) std::array<BYTE, SECURITY_MAX_SID_SIZE> sid{};
  DWORD size = static_cast<DWORD>(sid.size());
  if (!CreateWellKnownSid(type, nullptr, sid.data(), &size)) {
    std::printf("FAIL %s: CreateWellKnownSid (%lu)\n", label, GetLastError());
    return false;
  }

  BOOL member = FALSE;
  if (!CheckTokenMembership(token, sid.data(), &member)) {
    std::printf("FAIL %s: CheckTokenMembership (%lu)\n", label, GetLastError());
    return false;
  }

  const bool present = member != FALSE;
  const bool passed = present == expected;
  std::printf("%s %s: member=%d expected=%d\n", passed ? "PASS" : "FAIL", label, present, expected);
  return passed;
}

bool expectAccess(const char *label, const Path &path, DWORD access, bool allowed)
{
  const HANDLE file = CreateFileW(
      path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr
  );
  const DWORD result = file == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
  if (file != INVALID_HANDLE_VALUE)
    CloseHandle(file);
  const DWORD expected = allowed ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
  const bool matches = result == expected;
  std::printf("%s %s mask=0x%08lx result=%lu\n", matches ? "PASS" : "FAIL", label, access, result);
  return matches;
}

bool isStandardInteractiveAccount(HANDLE token)
{
  // Query an explicit impersonation token opened before the thread changes identity.
  HANDLE membershipToken = nullptr;
  if (!DuplicateTokenEx(token, TOKEN_QUERY, nullptr, SecurityImpersonation, TokenImpersonation, &membershipToken)) {
    std::printf("FAIL: duplicate disposable account token (%lu)\n", GetLastError());
    return false;
  }
  const bool interactive = expectTokenMembership(membershipToken, "interactive group", WinInteractiveSid, true);
  const bool nonAdministrator =
      expectTokenMembership(membershipToken, "built-in administrators group", WinBuiltinAdministratorsSid, false);
  CloseHandle(membershipToken);
  return interactive && nonAdministrator;
}

bool probe(const Path &root, bool hasPlugins)
{
  const auto bin = root / L"bin";
  const auto gui = bin / L"synergy.exe";
  const auto logs = root / L"logs";
  const auto service = logs / L"service";
  const auto user = root / L"user";
  const auto accounts = user / L"accounts";
  const auto defaults = user / L"defaults";
  bool passed = expectAccess("bin read", bin, FILE_LIST_DIRECTORY, true);
  passed &= expectAccess("GUI execute", gui, FILE_EXECUTE, true);
  passed &= expectAccess("account log subdirectory creation", logs / L"accounts", FILE_ADD_SUBDIRECTORY, true);
  passed &= expectAccess("account settings subdirectory creation", accounts, FILE_ADD_SUBDIRECTORY, true);
  passed &= expectAccess("default settings read", defaults, FILE_LIST_DIRECTORY, true);
  passed &= expectAccess("service log read", service, FILE_LIST_DIRECTORY, true);
  passed &= expectAccess("install parent delete-child", root.parent_path(), FILE_DELETE_CHILD, false);

  for (const DWORD access :
       {DWORD{FILE_ADD_FILE}, DWORD{FILE_ADD_SUBDIRECTORY}, DWORD{FILE_DELETE_CHILD}, DWORD{DELETE}, DWORD{WRITE_DAC},
        DWORD{WRITE_OWNER}}) {
    passed &= expectAccess("install root", root, access, false);
    passed &= expectAccess("bin", bin, access, false);
    passed &= expectAccess("user root", user, access, false);
    passed &= expectAccess("default settings", defaults, access, false);
    passed &= expectAccess("service logs", service, access, false);
    if (hasPlugins)
      passed &= expectAccess("plugins", root / L"plugins", access, false);
  }
  for (const DWORD access :
       {DWORD{FILE_WRITE_DATA}, DWORD{FILE_APPEND_DATA}, DWORD{DELETE}, DWORD{WRITE_DAC}, DWORD{WRITE_OWNER}}) {
    passed &= expectAccess("GUI binary", gui, access, false);
  }
  return passed;
}

bool probeAccountLog(const Path &root)
{
  HANDLE token = nullptr;
  if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
    return false;
  DWORD size = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  std::vector<BYTE> data(size);
  const bool tokenRead = size != 0 && GetTokenInformation(token, TokenUser, data.data(), size, &size);
  CloseHandle(token);
  if (!tokenRead)
    return false;
  LPWSTR sidText = nullptr;
  if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(data.data())->User.Sid, &sidText))
    return false;
  const std::wstring sid(sidText);
  LocalFree(sidText);
  const auto account = root / L"logs" / L"accounts" / (L"TpProbe-" + sid.substr(2));
  const auto path = account / L"probe.log";
  const std::wstring sddl = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;" + sid + L")";
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
    return false;
  SECURITY_ATTRIBUTES security{sizeof(security), descriptor, FALSE};
  const bool directoryCreated = CreateDirectoryW(account.c_str(), &security) != FALSE;
  LocalFree(descriptor);
  if (!directoryCreated)
    return false;
  const char first[] = "first\n";
  const char second[] = "second\n";
  char contents[sizeof(first) + sizeof(second) - 2]{};
  HANDLE file =
      CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    std::printf("FAIL account log create (%lu)\n", GetLastError());
    if (!RemoveDirectoryW(account.c_str()))
      std::printf("FAIL account log directory cleanup (%lu)\n", GetLastError());
    return false;
  }
  const auto cleanup = [&] {
    const bool fileRemoved = DeleteFileW(path.c_str()) != FALSE;
    const DWORD fileError = fileRemoved ? ERROR_SUCCESS : GetLastError();
    const bool directoryRemoved = RemoveDirectoryW(account.c_str()) != FALSE;
    const DWORD directoryError = directoryRemoved ? ERROR_SUCCESS : GetLastError();
    if (!fileRemoved)
      std::printf("FAIL account log file cleanup (%lu)\n", fileError);
    if (!directoryRemoved)
      std::printf("FAIL account log directory cleanup (%lu)\n", directoryError);
    return fileRemoved && directoryRemoved;
  };
  DWORD written = 0;
  bool passed = WriteFile(file, first, sizeof(first) - 1, &written, nullptr) != FALSE && written == sizeof(first) - 1;
  CloseHandle(file);
  file = INVALID_HANDLE_VALUE;
  if (!passed) {
    std::printf("FAIL account log write (%lu)\n", GetLastError());
    cleanup();
    return false;
  }
  file = CreateFileW(
      path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr
  );
  passed = file != INVALID_HANDLE_VALUE;
  if (passed)
    passed = WriteFile(file, second, sizeof(second) - 1, &written, nullptr) != FALSE && written == sizeof(second) - 1;
  if (file != INVALID_HANDLE_VALUE)
    CloseHandle(file);
  if (!passed) {
    std::printf("FAIL account log append (%lu)\n", GetLastError());
    cleanup();
    return false;
  }
  file =
      CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file != INVALID_HANDLE_VALUE)
    passed = ReadFile(file, contents, sizeof(contents), &written, nullptr) != FALSE && written == sizeof(contents) &&
             std::string_view(contents, written) == "first\nsecond\n";
  else
    passed = false;
  if (file != INVALID_HANDLE_VALUE)
    CloseHandle(file);
  const bool cleaned = cleanup();
  std::printf("%s account log create/write/append/read/remove\n", passed && cleaned ? "PASS:" : "FAIL:");
  return passed && cleaned;
}

bool probeReadableFile(const Path &path, const char *label)
{
  HANDLE file = CreateFileW(
      path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
      FILE_ATTRIBUTE_NORMAL, nullptr
  );
  if (file == INVALID_HANDLE_VALUE) {
    std::printf("FAIL %s read (%lu)\n", label, GetLastError());
    return false;
  }
  char buffer[256]{};
  DWORD read = 0;
  const bool passed = ReadFile(file, buffer, sizeof(buffer), &read, nullptr) != FALSE && read != 0;
  CloseHandle(file);
  std::printf("%s %s read\n", passed ? "PASS:" : "FAIL:", label);
  return passed;
}

bool probeTranslations(const Path &translations)
{
  const DWORD attributes = GetFileAttributesW(translations.c_str());
  if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
      (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
    std::puts("FAIL: translations directory is not accessible as a plain directory");
    return false;
  }

  WIN32_FIND_DATAW entry{};
  const auto pattern = translations / L"*.qm";
  const HANDLE search = FindFirstFileW(pattern.c_str(), &entry);
  if (search == INVALID_HANDLE_VALUE) {
    std::printf("FAIL translation search (%lu)\n", GetLastError());
    return false;
  }

  bool found = false;
  bool passed = true;
  do {
    if (!(entry.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
      found = true;
      passed &= probeReadableFile(translations / entry.cFileName, "translation");
    }
  } while (FindNextFileW(search, &entry));
  const DWORD enumerationError = GetLastError();
  FindClose(search);
  if (enumerationError != ERROR_NO_MORE_FILES) {
    std::printf("FAIL translation enumeration (%lu)\n", enumerationError);
    return false;
  }
  if (!found)
    std::puts("FAIL: translations directory contains no ordinary .qm files");
  return found && passed;
}

} // namespace

int wmain(int argc, wchar_t **argv)
{
  const auto root = argc >= 3 ? Path(argv[2]).lexically_normal() : Path();
  const auto mode = argc >= 2 ? std::wstring_view(argv[1]) : std::wstring_view();
  if (mode == L"--rollback-service-pid" || mode == L"--rollback-service-stopped")
    return rollbackServiceProbe(argc, argv, root, mode);
  if (argc != 3 || mode != L"--disposable" || !isInstalledLayout(root)) {
    std::fputs("Usage: WindowsMsiAccessProbe --disposable <installed MSI root on a disposable host>\n", stderr);
    return 2;
  }
  const bool hasPlugins = GetFileAttributesW((root / L"plugins").c_str()) != INVALID_FILE_ATTRIBUTES;
  const auto translations = root / L"translations";
  const bool expectsTranslations =
      GetFileAttributesW(translations.c_str()) != INVALID_FILE_ATTRIBUTES ||
      GetFileAttributesW((root / L"bin" / L"Qt6Core.dll").c_str()) != INVALID_FILE_ATTRIBUTES;
  constexpr wchar_t hex[] = L"0123456789abcdef";
  std::array<UCHAR, 24> random{};
  if (BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) !=
      0) {
    std::puts("FAIL: random account material");
    return 1;
  }
  std::wstring name = L"TpProbe";
  std::wstring password = L"A9@z";
  for (size_t i = 0; i < random.size(); ++i) {
    auto &destination = i < 6 ? name : password;
    destination.push_back(hex[random[i] >> 4]);
    destination.push_back(hex[random[i] & 0x0f]);
  }
  SecureZeroMemory(random.data(), random.size());

  USER_INFO_1 user{};
  user.usri1_name = name.data();
  user.usri1_password = password.data();
  user.usri1_priv = USER_PRIV_USER;
  user.usri1_flags = UF_SCRIPT | UF_NORMAL_ACCOUNT;
  const auto created = NetUserAdd(nullptr, 1, reinterpret_cast<LPBYTE>(&user), nullptr);
  if (created != NERR_Success) {
    SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
    std::printf("FAIL: create disposable account (%lu)\n", created);
    return 1;
  }

  HANDLE token = nullptr;
  const auto loggedOn =
      LogonUserW(name.c_str(), L".", password.c_str(), LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &token);
  const DWORD logonError = loggedOn ? ERROR_SUCCESS : GetLastError();
  SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
  bool passed = false;
  if (!loggedOn) {
    std::printf("FAIL: log on as disposable account (%lu)\n", logonError);
  } else if (!isStandardInteractiveAccount(token)) {
    std::puts("FAIL: expected an interactive non-administrator token");
  } else {
    try {
      std::thread worker([&] {
        if (!ImpersonateLoggedOnUser(token)) {
          std::printf("FAIL: impersonate disposable account (%lu)\n", GetLastError());
          return;
        }
        std::puts("PASS: interactive non-administrator token");
        try {
          passed = probe(root, hasPlugins);
          passed &= probeReadableFile(root / L"licenses" / L"LICENSE", "license");
          if (expectsTranslations)
            passed &= probeTranslations(translations);
          passed &= probeAccountLog(root);
        } catch (...) {
          std::puts("FAIL: could not finish disposable access checks");
          passed = false;
        }
        if (!RevertToSelf()) {
          std::printf("FAIL: revert disposable account (%lu)\n", GetLastError());
          passed = false;
        }
      });
      worker.join();
    } catch (...) {
      std::puts("FAIL: could not start disposable access worker");
      passed = false;
    }
  }
  if (token)
    CloseHandle(token);
  const auto removed = NetUserDel(nullptr, name.c_str());
  std::printf("%s: disposable account removal (%lu)\n", removed == NERR_Success ? "PASS" : "FAIL", removed);
  return passed && removed == NERR_Success ? 0 : 1;
}
