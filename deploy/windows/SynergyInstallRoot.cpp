// SPDX-License-Identifier: MIT

#include <windows.h>

#include <msi.h>
#include <msiquery.h>
#include <sddl.h>

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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

// Registry staging for the identity chain captured by the deferred prepare
// action. The key lives under HKLM so only elevated principals can create or
// modify it, and its DACL is explicitly restricted to SYSTEM and Administrators.
constexpr wchar_t kGuardKeyPrefix[] = L"SOFTWARE\\TuPig Synergy\\InstallerGuard\\";

bool validGuardCode(const std::wstring &code)
{
  return code.size() >= 10 && code.size() <= 64 && code.find(L'\\') == std::wstring::npos &&
         code.find(L'/') == std::wstring::npos && code.find(L'\n') == std::wstring::npos;
}

std::wstring guardKeyPath(const std::wstring &code)
{
  return std::wstring(kGuardKeyPrefix) + code;
}

bool setRegistryValue(HKEY key, const wchar_t *name, DWORD type, const void *data, DWORD bytes)
{
  return RegSetValueExW(key, name, 0, type, static_cast<const BYTE *>(data), bytes) == ERROR_SUCCESS;
}

bool writeGuardChain(const std::wstring &code, const std::vector<synergy::msi::NodeStamp> &chain)
{
  if (chain.empty() || chain.size() > 128)
    return false;
  const std::wstring subKey = guardKeyPath(code);

  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
          L"O:BAD:P(A;;KA;;;SY)(A;;KA;;;BA)", SDDL_REVISION_1, &descriptor, nullptr
      ))
    return false;
  SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
  RegDeleteTreeW(HKEY_LOCAL_MACHINE, subKey.c_str());
  HKEY key = nullptr;
  const LSTATUS created =
      RegCreateKeyExW(HKEY_LOCAL_MACHINE, subKey.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, &attributes, &key, nullptr);
  if (created != ERROR_SUCCESS || !key) {
    LocalFree(descriptor);
    return false;
  }

  bool ok = RegSetKeySecurity(key, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, descriptor) ==
            ERROR_SUCCESS;
  LocalFree(descriptor);
  const DWORD count = static_cast<DWORD>(chain.size());
  if (ok)
    ok = setRegistryValue(key, L"Count", REG_DWORD, &count, sizeof(count));
  for (size_t index = 0; ok && index < chain.size(); ++index) {
    const auto suffix = std::to_wstring(index);
    const auto &node = chain[index];
    const unsigned long long serial64 = node.volumeSerial;
    const unsigned long long index64 = (static_cast<unsigned long long>(node.indexHigh) << 32) | node.indexLow;
    const std::wstring pathValueName = L"Path" + suffix;
    const std::wstring serialName = L"Serial" + suffix;
    const std::wstring indexName = L"Index" + suffix;
    ok = setRegistryValue(
             key, pathValueName.c_str(), REG_SZ, node.path.c_str(),
             static_cast<DWORD>((node.path.size() + 1) * sizeof(wchar_t))
         ) &&
         setRegistryValue(key, serialName.c_str(), REG_QWORD, &serial64, sizeof(serial64)) &&
         setRegistryValue(key, indexName.c_str(), REG_QWORD, &index64, sizeof(index64));
  }
  RegCloseKey(key);
  if (!ok)
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, subKey.c_str());
  return ok;
}

bool readGuardChain(const std::wstring &code, std::vector<synergy::msi::NodeStamp> &chain)
{
  chain.clear();
  const std::wstring subKey = guardKeyPath(code);
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, subKey.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS || !key)
    return false;

  DWORD count = 0;
  DWORD bytes = sizeof(count);
  DWORD type = 0;
  bool ok =
      RegQueryValueExW(key, L"Count", nullptr, &type, reinterpret_cast<BYTE *>(&count), &bytes) == ERROR_SUCCESS &&
      type == REG_DWORD && count >= 1 && count <= 128;

  for (DWORD index = 0; ok && index < count; ++index) {
    const auto suffix = std::to_wstring(index);
    const std::wstring pathValueName = L"Path" + suffix;
    const std::wstring serialName = L"Serial" + suffix;
    const std::wstring indexName = L"Index" + suffix;

    std::wstring path(32768, L'\0');
    bytes = static_cast<DWORD>(path.size() * sizeof(wchar_t));
    type = 0;
    ok = RegQueryValueExW(key, pathValueName.c_str(), nullptr, &type, reinterpret_cast<BYTE *>(path.data()), &bytes) ==
             ERROR_SUCCESS &&
         type == REG_SZ && bytes >= sizeof(wchar_t) && bytes % sizeof(wchar_t) == 0;
    if (!ok)
      break;
    path.resize(bytes / sizeof(wchar_t) - 1);
    while (!path.empty() && path.back() == L'\0')
      path.pop_back();

    unsigned long long serial = 0;
    unsigned long long index64 = 0;
    type = 0;
    bytes = sizeof(serial);
    ok = RegQueryValueExW(key, serialName.c_str(), nullptr, &type, reinterpret_cast<BYTE *>(&serial), &bytes) ==
             ERROR_SUCCESS &&
         type == REG_QWORD && bytes == sizeof(serial);
    if (!ok)
      break;
    bytes = sizeof(index64);
    ok = RegQueryValueExW(key, indexName.c_str(), nullptr, &type, reinterpret_cast<BYTE *>(&index64), &bytes) ==
             ERROR_SUCCESS &&
         type == REG_QWORD && bytes == sizeof(index64);
    if (!ok)
      break;

    synergy::msi::NodeStamp node;
    node.path = std::move(path);
    node.volumeSerial = static_cast<unsigned long>(serial);
    node.indexHigh = static_cast<unsigned long>((index64 >> 32) & 0xffffffffULL);
    node.indexLow = static_cast<unsigned long>(index64 & 0xffffffffULL);
    chain.push_back(std::move(node));
  }
  RegCloseKey(key);
  if (!ok)
    chain.clear();
  return ok;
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
    if (maintenance && getProperty(install, L"REMOVE", remove) && samePath(remove, L"ALL")) {
      // Uninstall of everything writes no payload, but commit/rollback still
      // run their staging cleanup so give them the product code as well.
      std::wstring productCode;
      if (!getProperty(install, L"ProductCode", productCode) || !validGuardCode(productCode) ||
          MsiSetPropertyW(install, L"SynergyRollbackGuard", productCode.c_str()) != ERROR_SUCCESS ||
          MsiSetPropertyW(install, L"SynergyCommitGuard", productCode.c_str()) != ERROR_SUCCESS)
        return reject(install);
      return ERROR_SUCCESS;
    }

    std::wstring productCode;
    if (!getProperty(install, L"ProductCode", productCode) || !validGuardCode(productCode))
      return reject(install);
    const std::wstring prepareData = std::wstring(registered.empty() ? L"0|" : L"1|") + productCode + L"|" + *root;
    // MSI passes the value of the property named after each deferred, rollback
    // or commit action to it as CustomActionData (the same convention
    // MigrateLegacyData and StageDataRemoval already use).
    const std::pair<const wchar_t *, const std::wstring *> entries[] = {
        {L"SynergyPrepareInstallRoot", &prepareData},
        {L"SynergyVerifyInstallRoot", &productCode},
        {L"SynergyRollbackGuard", &productCode},
        {L"SynergyCommitGuard", &productCode},
    };
    for (const auto &entry : entries) {
      if (MsiSetPropertyW(install, entry.first, entry.second->c_str()) != ERROR_SUCCESS)
        return reject(install);
    }
    return synergy::msi::safeDestination(*root, !registered.empty()) ? ERROR_SUCCESS : reject(install);
  } catch (...) {
    return reject(install);
  }
}

namespace {
void logDetail(MSIHANDLE install, const wchar_t *text)
{
  if (const MSIHANDLE record = MsiCreateRecord(0)) {
    MsiRecordSetStringW(record, 0, text);
    MsiProcessMessage(install, INSTALLMESSAGE_INFO, record);
    MsiCloseHandle(record);
  }
}
} // namespace

// Deferred SYSTEM action inside the MSI transaction. Creates any missing
// directory levels with a strict DACL, tightens the install root DACL and
// records the directory identity chain so replacement after preflight is
// detected before payload folders are created.
extern "C" __declspec(dllexport) UINT __stdcall SynergyPrepareInstallRoot(MSIHANDLE install)
{
  try {
    std::wstring data;
    if (!getProperty(install, L"CustomActionData", data))
      return reject(install);
    const auto first = data.find(L'|');
    const auto second = first == std::wstring::npos ? std::wstring::npos : data.find(L'|', first + 1);
    if (first == std::wstring::npos || second == std::wstring::npos)
      return reject(install);
    const std::wstring flag = data.substr(0, first);
    if (flag != L"0" && flag != L"1")
      return reject(install);
    const std::wstring productCode = data.substr(first + 1, second - first - 1);
    if (!validGuardCode(productCode))
      return reject(install);
    const auto root = normalizedRoot(data.substr(second + 1));
    if (!root)
      return reject(install);

    std::vector<synergy::msi::NodeStamp> chain;
    if (!synergy::msi::prepareInstallRoot(*root, flag == L"1", chain)) {
      logDetail(install, L"SynergyPrepareInstallRoot: prepareInstallRoot refused the root");
      return reject(install);
    }
    if (!writeGuardChain(productCode, chain)) {
      logDetail(install, L"SynergyPrepareInstallRoot: could not persist the identity chain");
      return reject(install);
    }
    return ERROR_SUCCESS;
  } catch (...) {
    return reject(install);
  }
}

// Deferred SYSTEM action sequenced immediately before the installer's folder
// and payload file creation. Refuses the install if any directory on the
// recorded chain (or the root's strict DACL) changed since preparation.
extern "C" __declspec(dllexport) UINT __stdcall SynergyVerifyInstallRoot(MSIHANDLE install)
{
  try {
    std::wstring productCode;
    if (!getProperty(install, L"CustomActionData", productCode) || !validGuardCode(productCode))
      return reject(install);
    std::vector<synergy::msi::NodeStamp> chain;
    if (!readGuardChain(productCode, chain) || !synergy::msi::verifyInstallRootChain(chain))
      return reject(install);
    return ERROR_SUCCESS;
  } catch (...) {
    return reject(install);
  }
}

namespace {
UINT clearGuardStaging(MSIHANDLE install)
{
  std::wstring productCode;
  if (getProperty(install, L"CustomActionData", productCode) && validGuardCode(productCode))
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, guardKeyPath(productCode).c_str());
  // Cleanup never turns a rollback or a successful commit into a failure.
  return ERROR_SUCCESS;
}
} // namespace

extern "C" __declspec(dllexport) UINT __stdcall SynergyRollbackInstallRootGuard(MSIHANDLE install)
{
  try {
    return clearGuardStaging(install);
  } catch (...) {
    return ERROR_SUCCESS;
  }
}

extern "C" __declspec(dllexport) UINT __stdcall SynergyCommitInstallRootGuard(MSIHANDLE install)
{
  try {
    return clearGuardStaging(install);
  } catch (...) {
    return ERROR_SUCCESS;
  }
}
