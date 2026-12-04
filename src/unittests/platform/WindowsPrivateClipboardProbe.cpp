/* SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception */

#include "base/FinalAction.h"
#include "base/Log.h"
#include "platform/win32/MSWindowsClipboard.h"

#include <bcrypt.h>
#include <sddl.h>
#include <tlhelp32.h>

#include <array>
#include <cerrno>
#include <cstdio>
#include <cwchar>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

constexpr std::wstring_view kStationPrefix = L"TuPigPrivateClipboard-";
constexpr wchar_t kDesktopName[] = L"Fixture";

enum class Outcome : DWORD
{
  Passed,
  Arguments,
  Station,
  Desktop,
  Launch,
  Timeout,
  ChildExit,
  PrivateContext,
  OwnerWindow,
  ClipboardPreflight,
  RoundTrip,
  Cleanup,
};

std::wstring imagePath(HANDLE process)
{
  std::wstring path(32768, L'\0');
  DWORD length = static_cast<DWORD>(path.size());
  if (!QueryFullProcessImageNameW(process, 0, path.data(), &length)) {
    return {};
  }
  path.resize(length);
  return path;
}

std::wstring objectName(HANDLE object)
{
  std::array<wchar_t, 256> name{};
  const auto size = static_cast<DWORD>(name.size() * sizeof(wchar_t));
  DWORD used = 0;
  if (!object || !GetUserObjectInformationW(object, UOI_NAME, name.data(), size, &used) || used > size ||
      name.back() != L'\0') {
    return {};
  }
  return name.data();
}

DWORD actualParentPid()
{
  const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) {
    return 0;
  }
  const auto close = synergy::finally([&] { CloseHandle(snapshot); });
  PROCESSENTRY32W entry{};
  entry.dwSize = static_cast<DWORD>(sizeof(entry));
  if (Process32FirstW(snapshot, &entry)) {
    do {
      if (entry.th32ProcessID == GetCurrentProcessId()) {
        return entry.th32ParentProcessID;
      }
    } while (Process32NextW(snapshot, &entry));
  }
  return 0;
}

std::wstring stationPrefix(DWORD pid)
{
  return std::wstring(kStationPrefix) + std::to_wstring(pid) + L"-";
}

bool verifiedPrivateContext(const std::wstring &stationName, HANDLE parent)
{
  const DWORD pid = GetProcessId(parent);
  DWORD parentSession = 0;
  DWORD childSession = 0;
  const auto path = imagePath(GetCurrentProcess());
  if (!pid || pid != actualParentPid() || WaitForSingleObject(parent, 0) != WAIT_TIMEOUT || path.empty() ||
      imagePath(parent) != path || !ProcessIdToSessionId(pid, &parentSession) ||
      !ProcessIdToSessionId(GetCurrentProcessId(), &childSession) || parentSession != childSession) {
    return false;
  }

  const auto prefix = stationPrefix(pid);
  if (!stationName.starts_with(prefix) || stationName.size() != prefix.size() + 32 ||
      stationName.find_first_not_of(L"0123456789abcdef", prefix.size()) != std::wstring::npos) {
    return false;
  }
  const auto station = GetProcessWindowStation();
  const auto desktop = GetThreadDesktop(GetCurrentThreadId());
  USEROBJECTFLAGS flags{};
  DWORD size = 0;
  return objectName(station) == stationName && objectName(desktop) == kDesktopName &&
         GetUserObjectInformationW(station, UOI_FLAGS, &flags, static_cast<DWORD>(sizeof(flags)), &size) &&
         !(flags.dwFlags & WSF_VISIBLE);
}

Outcome verifyClipboard(HWND window)
{
  Log log;
  MSWindowsClipboard clipboard(window);
  constexpr IClipboard::Time timestamp = 42;
  using enum IClipboard::Format;
  if (!clipboard.open(timestamp)) {
    return Outcome::ClipboardPreflight;
  }
  SetLastError(ERROR_SUCCESS);
  const bool empty = CountClipboardFormats() == 0 && GetLastError() == ERROR_SUCCESS;
  if (!empty || GetOpenClipboardWindow() != window || GetClipboardOwner() != nullptr ||
      MSWindowsClipboard::isOwnedBySynergy()) {
    clipboard.close();
    return Outcome::ClipboardPreflight;
  }

  // The only content written to this station is synthetic ASCII.
  constexpr char text[] = "TuPig clipboard fixture\nsecond line";
  constexpr char html[] = "<b>TuPig clipboard fixture</b>";
  const bool owned = clipboard.empty() && MSWindowsClipboard::isOwnedBySynergy() && GetClipboardOwner() == window;
  if (owned) {
    clipboard.add(Text, text);
    clipboard.add(HTML, html);
  }
  const bool roundTrip = owned && clipboard.getTime() == timestamp && clipboard.has(Text) && clipboard.has(HTML) &&
                         clipboard.get(Text) == text && clipboard.get(HTML) == html;
  const bool cleared = clipboard.emptyUnowned() && !MSWindowsClipboard::isOwnedBySynergy() && !clipboard.has(Text) &&
                       !clipboard.has(HTML);
  SetLastError(ERROR_SUCCESS);
  const bool noFormats = CountClipboardFormats() == 0 && GetLastError() == ERROR_SUCCESS;
  clipboard.close();
  const bool closed = GetOpenClipboardWindow() == nullptr;
  if (!cleared || !noFormats || !closed) {
    return Outcome::Cleanup;
  }
  return roundTrip ? Outcome::Passed : Outcome::RoundTrip;
}

Outcome runChild(const wchar_t *stationName, const wchar_t *parentValue)
{
  const std::wstring_view argument(parentValue);
  if (argument.empty() || argument.find_first_not_of(L"0123456789") != std::wstring_view::npos) {
    return Outcome::PrivateContext;
  }
  errno = 0;
  const auto inherited = std::wcstoull(parentValue, nullptr, 10);
  const auto parent = reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(inherited));
  if (errno || !parent || reinterpret_cast<ULONG_PTR>(parent) != inherited ||
      !verifiedPrivateContext(stationName, parent)) {
    return Outcome::PrivateContext;
  }

  const auto window =
      CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (!window) {
    return Outcome::OwnerWindow;
  }
  DWORD owner = 0;
  const DWORD thread = GetWindowThreadProcessId(window, &owner);
  const bool owned = owner == GetCurrentProcessId() && thread == GetCurrentThreadId() && !IsWindowVisible(window);
  const auto result = owned ? verifyClipboard(window) : Outcome::OwnerWindow;
  return DestroyWindow(window) ? result : Outcome::Cleanup;
}

Outcome launchChild(const std::wstring &stationName)
{
  const auto path = imagePath(GetCurrentProcess());
  HANDLE parent = nullptr;
  if (path.empty() || !DuplicateHandle(
                          GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &parent,
                          PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, TRUE, 0
                      )) {
    return Outcome::Launch;
  }
  const auto closeParent = synergy::finally([&] { CloseHandle(parent); });

  SIZE_T size = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
  if (size == 0) {
    return Outcome::Launch;
  }
  std::vector<BYTE> buffer(size);
  auto *attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
  if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) {
    return Outcome::Launch;
  }
  const auto deleteAttributes = synergy::finally([&] { DeleteProcThreadAttributeList(attributes); });
  if (!UpdateProcThreadAttribute(
          attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &parent, sizeof(parent), nullptr, nullptr
      )) {
    return Outcome::Launch;
  }

  auto desktop = stationName + L"\\" + kDesktopName;
  auto command = L"\"" + path + L"\" --private-clipboard-child " + stationName + L" " +
                 std::to_wstring(reinterpret_cast<ULONG_PTR>(parent));
  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = static_cast<DWORD>(sizeof(startup));
  startup.StartupInfo.lpDesktop = desktop.data();
  startup.lpAttributeList = attributes;
  PROCESS_INFORMATION info{};
  if (!CreateProcessW(
          path.c_str(), command.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
          nullptr, nullptr, &startup.StartupInfo, &info
      )) {
    return Outcome::Launch;
  }
  CloseHandle(info.hThread);
  const auto childProcess = info.hProcess;
  const auto closeChild = synergy::finally([&] { CloseHandle(childProcess); });
  if (WaitForSingleObject(childProcess, 15000) != WAIT_OBJECT_0) {
    // Only the exact subprocess created by this probe may be stopped.
    if (!TerminateProcess(childProcess, static_cast<UINT>(Outcome::Timeout)) ||
        WaitForSingleObject(childProcess, 5000) != WAIT_OBJECT_0) {
      return Outcome::Cleanup;
    }
    return Outcome::Timeout;
  }
  DWORD result = 0;
  if (!GetExitCodeProcess(childProcess, &result) || result > static_cast<DWORD>(Outcome::Cleanup)) {
    return Outcome::ChildExit;
  }
  return static_cast<Outcome>(result);
}

bool privateSecurity(PSECURITY_DESCRIPTOR &descriptor)
{
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    return false;
  }
  const auto closeToken = synergy::finally([&] { CloseHandle(token); });
  DWORD size = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  if (size == 0) {
    return false;
  }
  std::vector<BYTE> tokenStorage(size);
  if (!GetTokenInformation(token, TokenUser, tokenStorage.data(), size, &size)) {
    return false;
  }
  LPWSTR sid = nullptr;
  if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(tokenStorage.data())->User.Sid, &sid)) {
    return false;
  }
  const auto freeSid = synergy::finally([&] { LocalFree(sid); });
  const auto sddl = std::wstring(L"D:P(A;;GA;;;SY)(A;;GA;;;") + sid + L")";
  return ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr);
}

Outcome runParent()
{
  std::array<UCHAR, 16> entropy{};
  if (BCryptGenRandom(nullptr, entropy.data(), static_cast<ULONG>(entropy.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) !=
      0) {
    return Outcome::Station;
  }
  auto stationName = stationPrefix(GetCurrentProcessId());
  constexpr wchar_t hex[] = L"0123456789abcdef";
  for (const auto byte : entropy) {
    stationName += hex[byte >> 4];
    stationName += hex[byte & 15];
  }
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!privateSecurity(descriptor)) {
    return Outcome::Station;
  }
  const auto freeDescriptor = synergy::finally([&] { LocalFree(descriptor); });
  SECURITY_ATTRIBUTES security{static_cast<DWORD>(sizeof(security)), descriptor, FALSE};

  const auto originalStation = GetProcessWindowStation();
  if (!originalStation) {
    return Outcome::Station;
  }
  const auto station = CreateWindowStationW(
      stationName.c_str(), CWF_CREATE_ONLY, WINSTA_CREATEDESKTOP | WINSTA_READATTRIBUTES, &security
  );
  if (!station) {
    return Outcome::Station;
  }
  if (!SetProcessWindowStation(station)) {
    return CloseWindowStation(station) ? Outcome::Station : Outcome::Cleanup;
  }

  HDESK desktop = nullptr;
  // CreateDesktop associates its handle with the creating thread. Let that
  // thread exit before closing the desktop and restore only our own process.
  try {
    std::thread creator([&] {
      desktop =
          CreateDesktopW(kDesktopName, nullptr, nullptr, 0, DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS, &security);
    });
    creator.join();
  } catch (...) {
    // The missing desktop is reported after restoring the launcher association.
  }
  const bool restored = SetProcessWindowStation(originalStation) != FALSE;
  const auto result = !restored ? Outcome::Cleanup : (desktop ? launchChild(stationName) : Outcome::Desktop);
  const bool desktopClosed = !desktop || CloseDesktop(desktop);
  const bool stationClosed = CloseWindowStation(station) != FALSE;
  return desktopClosed && stationClosed ? result : Outcome::Cleanup;
}

const char *label(Outcome result)
{
  switch (result) {
  case Outcome::Passed:
    return "private station, clipboard and cleanup verified";
  case Outcome::Arguments:
    return "explicit disposable argument required";
  case Outcome::Station:
    return "private window station unavailable";
  case Outcome::Desktop:
    return "private desktop unavailable";
  case Outcome::Launch:
    return "isolated child launch failed";
  case Outcome::Timeout:
    return "isolated child timed out";
  case Outcome::ChildExit:
    return "isolated child exited unexpectedly";
  case Outcome::PrivateContext:
    return "isolated child identity or window station rejected";
  case Outcome::OwnerWindow:
    return "hidden owner window unavailable";
  case Outcome::ClipboardPreflight:
    return "private clipboard preflight rejected";
  case Outcome::RoundTrip:
    return "synthetic clipboard round trip failed";
  case Outcome::Cleanup:
    return "isolated clipboard cleanup failed";
  }
  return "unknown probe failure";
}

} // namespace

int wmain(int argc, wchar_t **argv)
{
  if (argc == 4 && std::wstring_view(argv[1]) == L"--private-clipboard-child") {
    return static_cast<int>(runChild(argv[2], argv[3]));
  }
  const auto result =
      argc == 2 && std::wstring_view(argv[1]) == L"--disposable-private-clipboard" ? runParent() : Outcome::Arguments;
  std::printf("%s: %s\n", result == Outcome::Passed ? "PASS" : "FAIL", label(result));
  return static_cast<int>(result);
}
