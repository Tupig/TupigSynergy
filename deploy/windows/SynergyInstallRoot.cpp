// SPDX-License-Identifier: MIT

#include <windows.h>

#include <AclAPI.h>
#include <msi.h>
#include <msiquery.h>

#include <algorithm>
#include <array>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

struct Directory
{
  HANDLE handle = INVALID_HANDLE_VALUE;
  Directory() = default;
  Directory(const Directory &) = delete;
  Directory &operator=(const Directory &) = delete;
  Directory(Directory &&other) noexcept : handle(std::exchange(other.handle, INVALID_HANDLE_VALUE))
  {
  }
  ~Directory()
  {
    if (handle != INVALID_HANDLE_VALUE)
      CloseHandle(handle);
  }
};

bool trustedPrincipal(PSID sid)
{
  if (!sid)
    return false;
  if (IsWellKnownSid(sid, WinLocalSystemSid) || IsWellKnownSid(sid, WinBuiltinAdministratorsSid))
    return true;

  // TrustedInstaller owns protected operating-system directories on stock Windows.
  alignas(DWORD) std::array<BYTE, SECURITY_MAX_SID_SIZE> serviceSid;
  DWORD sidSize = static_cast<DWORD>(serviceSid.size());
  wchar_t domain[64]{};
  DWORD domainSize = static_cast<DWORD>(std::size(domain));
  SID_NAME_USE type{};
  return LookupAccountNameW(
             nullptr, L"NT SERVICE\\TrustedInstaller", serviceSid.data(), &sidSize, domain, &domainSize, &type
         ) &&
         EqualSid(sid, serviceSid.data());
}

// How much of the access control list the install root check insists on.
enum class AccessPolicy
{
  // No ordinary principal may hold write access.
  Strict,
  // An ordinary principal may hold write access only when the grant was
  // inherited from an ancestor. The volume's own policy produces such a
  // grant, and the installer replaces it with the component permissions a
  // few actions later. An explicit grant is refused because that is what an
  // attacker adds to make the installer write into a location they control.
  InheritedGrantsOnly,
  // The access control list is not this product's to judge. Only the owner
  // has to be trusted.
  OwnerOnly,
};

// Verify that only trusted principals can write to the directory.
//
// A fresh install must meet the strict bar: the folder is about to receive
// privileged payload, so an ordinary user must not be able to plant a file
// or swap a reparse point before the installer writes.
//
// An upgrade cannot demand the same of the folders it inherits. A product
// installed on a non-system volume sits under a "Program Files" whose access
// control list comes from the volume root and grants Authenticated Users
// write access. Refusing to upgrade would leave the user without any way to
// update.
bool protectedDirectory(
    HANDLE handle, DWORD prohibited, DWORD inheritedProhibited = 0, bool forNewChild = false,
    AccessPolicy policy = AccessPolicy::Strict
)
{
  PSID owner = nullptr;
  PACL acl = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (GetSecurityInfo(
          handle, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr, &acl,
          nullptr, &descriptor
      ) != ERROR_SUCCESS)
    return false;

  bool safe = trustedPrincipal(owner) && acl && IsValidAcl(acl);
  for (DWORD index = 0; safe && index < acl->AceCount; ++index) {
    void *entry = nullptr;
    if (!GetAce(acl, index, &entry)) {
      safe = false;
      break;
    }
    const auto *header = static_cast<const ACE_HEADER *>(entry);
    DWORD restricted = (header->AceFlags & INHERIT_ONLY_ACE) ? 0 : prohibited;
    if (header->AceFlags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE))
      restricted |= inheritedProhibited;
    if (!restricted || header->AceType == ACCESS_DENIED_ACE_TYPE)
      continue;
    if (header->AceType != ACCESS_ALLOWED_ACE_TYPE) {
      safe = false;
      break;
    }
    auto *ace = static_cast<ACCESS_ALLOWED_ACE *>(entry);
    // The CREATOR OWNER template has no effective grant on this directory.
    // Effective child grants use the concrete owner SID.
    constexpr BYTE creatorOwnerTemplate = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | INHERIT_ONLY_ACE;
    const bool stockTemplate = header->AceFlags == (creatorOwnerTemplate | INHERITED_ACE) ||
                               (forNewChild && header->AceFlags == creatorOwnerTemplate);
    if (stockTemplate && IsWellKnownSid(&ace->SidStart, WinCreatorOwnerSid))
      continue;
    if (policy == AccessPolicy::OwnerOnly)
      continue;
    GENERIC_MAPPING mapping{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
    DWORD rights = ace->Mask;
    MapGenericMask(&rights, &mapping);
    if (rights & restricted && !trustedPrincipal(&ace->SidStart)) {
      if (policy == AccessPolicy::Strict || !(header->AceFlags & INHERITED_ACE))
        safe = false;
    }
  }
  LocalFree(descriptor);
  return safe;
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

bool emptyDirectory(const std::wstring &path)
{
  WIN32_FIND_DATAW entry{};
  const HANDLE cursor = FindFirstFileW((path + L"\\*").c_str(), &entry);
  if (cursor == INVALID_HANDLE_VALUE)
    return GetLastError() == ERROR_FILE_NOT_FOUND;
  bool empty = true;
  do {
    const std::wstring_view name(entry.cFileName);
    empty = name == L"." || name == L"..";
  } while (empty && FindNextFileW(cursor, &entry));
  empty = empty && GetLastError() == ERROR_NO_MORE_FILES;
  FindClose(cursor);
  return empty;
}

bool safeDestination(const std::wstring &root, bool existingProduct)
{
  const auto drive = root.substr(0, 3);
  DWORD fsFlags = 0;
  if (GetDriveTypeW(drive.c_str()) != DRIVE_FIXED ||
      !GetVolumeInformationW(drive.c_str(), nullptr, 0, nullptr, nullptr, &fsFlags, nullptr, 0) ||
      !(fsFlags & FILE_PERSISTENT_ACLS))
    return false;

  // Hold opened ancestors without sharing delete while descending. Check the
  // final names to reject aliases as well as each component's reparse flag.
  std::vector<Directory> parents;
  constexpr DWORD changeDirectory = DELETE | WRITE_DAC | WRITE_OWNER | FILE_WRITE_ATTRIBUTES | FILE_WRITE_EA;
  constexpr DWORD writeTree = changeDirectory | FILE_DELETE_CHILD | FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY;
  for (size_t end = 3;;) {
    const std::wstring path = L"\\\\?\\" + root.substr(0, end);
    Directory directory;
    directory.handle = CreateFileW(
        path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr
    );
    if (directory.handle == INVALID_HANDLE_VALUE) {
      const DWORD error = GetLastError();
      return !existingProduct && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) && !parents.empty() &&
             protectedDirectory(parents.back().handle, writeTree, writeTree, true);
    }
    BY_HANDLE_FILE_INFORMATION info{};
    std::array<wchar_t, kPathLimit> canonical;
    if (!GetFileInformationByHandle(directory.handle, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != FILE_ATTRIBUTE_DIRECTORY)
      return false;
    const DWORD count = GetFinalPathNameByHandleW(
        directory.handle, canonical.data(), static_cast<DWORD>(canonical.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS
    );
    if (!count || count >= canonical.size() || !samePath(path, std::wstring_view(canonical.data(), count)))
      return false;

    const bool leaf = end == root.size();
    const DWORD prohibited = leaf ? writeTree : changeDirectory | FILE_DELETE_CHILD;
    // A fresh install owns every level of the path it creates and must keep
    // ordinary users out of all of them.
    //
    // An upgrade reuses the folder the previous product installed into. The
    // leaf is the folder this product owns, so an explicit write grant there
    // is refused; a grant inherited from the parent is the volume's policy
    // and the installer replaces it with the component permissions a few
    // actions later. The ancestors belong to the volume, and the volume root
    // carries an explicit list that no ancestor can inherit from, so only
    // their owner is judged.
    const AccessPolicy policy =
        !existingProduct ? AccessPolicy::Strict : (leaf ? AccessPolicy::InheritedGrantsOnly : AccessPolicy::OwnerOnly);
    if (!protectedDirectory(directory.handle, prohibited, leaf ? writeTree : 0, false, policy))
      return false;
    if (leaf)
      return existingProduct || emptyDirectory(path);

    parents.push_back(std::move(directory));
    const auto separator = root.find(L'\\', end == 3 ? end : end + 1);
    end = separator == std::wstring::npos ? root.size() : separator;
  }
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
    return safeDestination(*root, !registered.empty()) ? ERROR_SUCCESS : reject(install);
  } catch (...) {
    return reject(install);
  }
}
