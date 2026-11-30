/* SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <bcrypt.h>
#include <lm.h>

#include <array>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>

namespace {

using Path = std::filesystem::path;

bool isInstalledLayout(const Path &root)
{
  if (!root.is_absolute() || root == root.root_path())
    return false;
  const DWORD marker = GetFileAttributesW((root / L"bin" / L"synergy.install").c_str());
  return marker != INVALID_FILE_ATTRIBUTES && !(marker & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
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
  bool passed = expectAccess("bin read", bin, FILE_LIST_DIRECTORY, true);
  passed &= expectAccess("GUI execute", gui, FILE_EXECUTE, true);
  passed &= expectAccess("account log subdirectory creation", logs / L"accounts", FILE_ADD_SUBDIRECTORY, true);
  passed &= expectAccess("service log read", service, FILE_LIST_DIRECTORY, true);
  passed &= expectAccess("install parent delete-child", root.parent_path(), FILE_DELETE_CHILD, false);

  for (const DWORD access :
       {DWORD{FILE_ADD_FILE}, DWORD{FILE_ADD_SUBDIRECTORY}, DWORD{FILE_DELETE_CHILD}, DWORD{DELETE}, DWORD{WRITE_DAC},
        DWORD{WRITE_OWNER}}) {
    passed &= expectAccess("install root", root, access, false);
    passed &= expectAccess("bin", bin, access, false);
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

} // namespace

int wmain(int argc, wchar_t **argv)
{
  const auto root = argc == 3 ? Path(argv[2]).lexically_normal() : Path();
  if (argc != 3 || std::wstring_view(argv[1]) != L"--disposable" || !isInstalledLayout(root)) {
    std::fputs("Usage: WindowsMsiAccessProbe --disposable <installed MSI root on a disposable host>\n", stderr);
    return 2;
  }
  const bool hasPlugins = GetFileAttributesW((root / L"plugins").c_str()) != INVALID_FILE_ATTRIBUTES;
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
  } else if (!ImpersonateLoggedOnUser(token)) {
    std::printf("FAIL: impersonate disposable account (%lu)\n", GetLastError());
  } else {
    std::puts("PASS: interactive non-administrator token");
    try {
      passed = probe(root, hasPlugins);
    } catch (...) {
      std::puts("FAIL: could not finish disposable access checks");
    }
    if (!RevertToSelf()) {
      std::printf("FAIL: revert disposable account (%lu)\n", GetLastError());
      return 1;
    }
  }
  if (token)
    CloseHandle(token);
  const auto removed = NetUserDel(nullptr, name.c_str());
  std::printf("%s: disposable account removal (%lu)\n", removed == NERR_Success ? "PASS" : "FAIL", removed);
  return passed && removed == NERR_Success ? 0 : 1;
}
