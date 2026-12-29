// SPDX-License-Identifier: MIT

#include <windows.h>

#include <msi.h>
#include <msiquery.h>

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "InstallRootAcl.h"

namespace {

constexpr auto kInstallRoot = L"INSTALL_ROOT";
constexpr DWORD kPathLimit = 32768;

bool getProperty(MSIHANDLE install, const wchar_t *name, std::wstring &value)
{
  std::array<wchar_t, kPathLimit> buffer;
  DWORD length = static_cast<DWORD>(buffer.size());
  if (MsiGetPropertyW(install, name, buffer.data(), &length) != ERROR_SUCCESS)
    return false;
  value.assign(buffer.data(), length);
  return true;
}

bool samePath(std::wstring_view left, std::wstring_view right)
{
  return CompareStringOrdinal(
             left.data(), static_cast<int>(left.size()), right.data(), static_cast<int>(right.size()), TRUE
         ) == CSTR_EQUAL;
}

// CPack publishes the install root through ARPINSTALLLOCATION, but the
// standard INSTALLLOCATION property is what the installer database records,
// so MsiGetProductInfoEx can read it back. Older packages that predate the
// property fall back to the uninstall registry key, which every MSI writes.
std::wstring installedLocation(const wchar_t *productCode)
{
  std::array<wchar_t, kPathLimit> path;
  DWORD length = static_cast<DWORD>(path.size());
  if (MsiGetProductInfoExW(
          productCode, nullptr, MSIINSTALLCONTEXT_MACHINE, INSTALLPROPERTY_INSTALLLOCATION, path.data(), &length
      ) == ERROR_SUCCESS &&
      length > 0)
    return std::wstring(path.data(), length);

  const std::wstring key = std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\") + productCode;
  HKEY uninstall = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &uninstall) != ERROR_SUCCESS)
    return {};

  wchar_t buffer[kPathLimit]{};
  DWORD size = static_cast<DWORD>(std::size(buffer));
  const LSTATUS status =
      RegQueryValueExW(uninstall, L"InstallLocation", nullptr, nullptr, reinterpret_cast<LPBYTE>(buffer), &size);
  RegCloseKey(uninstall);
  if (status != ERROR_SUCCESS || size == 0)
    return {};
  return std::wstring(buffer, size);
}

// Query the installer database independently of public MSI properties.
bool registeredRoot(MSIHANDLE install, std::wstring &root, bool &maintenance)
{
  std::wstring currentProduct;
  if (!getProperty(install, L"ProductCode", currentProduct))
    return false;

  bool found = false;
  for (DWORD index = 0;; ++index) {
    wchar_t candidate[39]{};
    const UINT result = MsiEnumRelatedProductsW(SYNERGY_WINDOWS_UPGRADE_CODE, 0, index, candidate);
    if (result == ERROR_NO_MORE_ITEMS)
      break;
    if (result != ERROR_SUCCESS)
      return false;

    wchar_t state[16]{};
    DWORD length = static_cast<DWORD>(std::size(state));
    const UINT stateResult = MsiGetProductInfoExW(
        candidate, nullptr, MSIINSTALLCONTEXT_MACHINE, INSTALLPROPERTY_PRODUCTSTATE, state, &length
    );
    if (stateResult == ERROR_UNKNOWN_PRODUCT)
      continue;
    if (stateResult != ERROR_SUCCESS)
      return false;
    if (std::wstring_view(state, length) == L"1")
      continue;
    if (std::wstring_view(state, length) != L"5")
      return false;

    if (found)
      return false;

    found = true;
    root.assign(installedLocation(candidate));
    maintenance = samePath(candidate, currentProduct);
  }

  // A registered product whose location cannot be read is not the same as no
  // registered product: the guard must not treat the populated install root as
  // an unused folder. Keep the empty root but remember that one was found.
  if (found && root.empty())
    return false;
  return true;
}

UINT reject(MSIHANDLE install)
{
  if (const MSIHANDLE record = MsiCreateRecord(0)) {
    MsiRecordSetStringW(record, 0, L"SynergyRejectInstallRoot");
    MsiProcessMessage(install, INSTALLMESSAGE_INFO, record);
    MsiCloseHandle(record);
  }
  if (const MSIHANDLE record = MsiCreateRecord(1)) {
    MsiRecordSetInteger(record, 1, 25001);
    MsiProcessMessage(install, INSTALLMESSAGE_ERROR, record);
    MsiCloseHandle(record);
  }
  return ERROR_INSTALL_FAILURE;
}

std::optional<std::wstring> normalizedRoot(std::wstring root)
{
  std::replace(root.begin(), root.end(), L'/', L'\\');
  if (root.size() < 4 || root.size() >= kPathLimit - 4 || root[1] != L':' || root[2] != L'\\' ||
      !((root[0] >= L'A' && root[0] <= L'Z') || (root[0] >= L'a' && root[0] <= L'z')))
    return std::nullopt;
  if (root.back() == L'\\')
    root.pop_back();
  for (size_t start = 3; start < root.size();) {
    const auto end = root.find(L'\\', start);
    const auto part = std::wstring_view(root).substr(start, end == std::wstring::npos ? end : end - start);
    if (part.empty() || part.back() == L'.' || part.back() == L' ' ||
        part.find_first_of(L"<>:\"|?*") != std::wstring_view::npos ||
        std::any_of(part.begin(), part.end(), [](wchar_t c) { return c < 32; }))
      return std::nullopt;
    if (end == std::wstring::npos)
      break;
    start = end + 1;
    if (start == root.size())
      return std::nullopt;
  }
  return root;
}

} // namespace

extern "C" __declspec(dllexport) UINT __stdcall SynergyResolveInstallRoot(MSIHANDLE install)
{
  try {
    std::wstring requested;
    std::wstring registered;
    bool maintenance = false;
    if (!getProperty(install, kInstallRoot, requested))
      return reject(install);
    if (!requested.empty())
      return ERROR_SUCCESS;
    if (!registeredRoot(install, registered, maintenance))
      return reject(install);
    return registered.empty() || MsiSetPropertyW(install, kInstallRoot, registered.c_str()) == ERROR_SUCCESS
               ? ERROR_SUCCESS
               : reject(install);
  } catch (...) {
    return reject(install);
  }
}

extern "C" __declspec(dllexport) UINT __stdcall SynergyGuardInstallRoot(MSIHANDLE install)
{
  try {
    std::wstring registered;
    bool maintenance = false;
    std::array<wchar_t, kPathLimit> target;
    DWORD length = static_cast<DWORD>(target.size());
    if (MsiGetTargetPathW(install, kInstallRoot, target.data(), &length) != ERROR_SUCCESS ||
        !registeredRoot(install, registered, maintenance))
      return reject(install);
    const auto root = normalizedRoot(std::wstring(target.data(), length));
    if (!root)
      return reject(install);
    if (!registered.empty()) {
      const auto previous = normalizedRoot(registered);
      if (!previous || !samePath(*root, *previous))
        return reject(install);
    }
    std::wstring remove;
    if (maintenance && getProperty(install, L"REMOVE", remove) && samePath(remove, L"ALL"))
      return ERROR_SUCCESS;
    return synergy::msi::safeDestination(*root, !registered.empty()) ? ERROR_SUCCESS : reject(install);
  } catch (...) {
    return reject(install);
  }
}
