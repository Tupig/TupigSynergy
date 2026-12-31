// SPDX-License-Identifier: MIT

#include "InstallRootAcl.h"

#include <AclAPI.h>
#include <sddl.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace synergy::msi {
namespace {

constexpr auto kPathLimit = 32768;

// TrustedInstaller owns protected operating-system directories on stock Windows.
constexpr auto kTrustedInstallerSid = L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464";

// The rights that let a principal replace what the installer owns.
constexpr DWORD kReplacementRights =
    DELETE | WRITE_DAC | WRITE_OWNER | FILE_DELETE_CHILD | FILE_WRITE_ATTRIBUTES | GENERIC_ALL | GENERIC_WRITE;

// The rights that let a principal change what the installer stores.
constexpr DWORD kContentWriteRights = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA;

// Whether the installer writes a diagnosis of every folder it turns down.
//
// The environment variable keeps the release build silent. It only adds
// output; it never changes what the check accepts.
bool diagnostics()
{
  static const bool enabled = [] {
    wchar_t value[8]{};
    return GetEnvironmentVariableW(L"SYNERGY_ACL_DIAG", value, static_cast<DWORD>(std::size(value))) > 0;
  }();
  return enabled;
}

bool samePath(std::wstring_view left, std::wstring_view right)
{
  return CompareStringOrdinal(
             left.data(), static_cast<int>(left.size()), right.data(), static_cast<int>(right.size()), TRUE
         ) == CSTR_EQUAL;
}

class FileHandle
{
public:
  explicit FileHandle(HANDLE handle) : m_handle(handle)
  {
  }
  ~FileHandle()
  {
    if (m_handle != INVALID_HANDLE_VALUE) {
      CloseHandle(m_handle);
    }
  }
  FileHandle(const FileHandle &) = delete;
  FileHandle &operator=(const FileHandle &) = delete;
  FileHandle(FileHandle &&other) noexcept : m_handle(std::exchange(other.m_handle, INVALID_HANDLE_VALUE))
  {
  }
  FileHandle &operator=(FileHandle &&other) noexcept
  {
    if (this != &other) {
      if (m_handle != INVALID_HANDLE_VALUE) {
        CloseHandle(m_handle);
      }
      m_handle = std::exchange(other.m_handle, INVALID_HANDLE_VALUE);
    }
    return *this;
  }
  HANDLE get() const
  {
    return m_handle;
  }
  bool valid() const
  {
    return m_handle != INVALID_HANDLE_VALUE;
  }

private:
  HANDLE m_handle;
};

// The TrustedInstaller principal, resolved from its well-known identifier so
// the check also works on editions where the service account is not named.
PSID trustedInstallerSid()
{
  static PSID sid = [] {
    PSID resolved = nullptr;
    return ConvertStringSidToSidW(kTrustedInstallerSid, &resolved) ? resolved : nullptr;
  }();
  return sid;
}

// A directory opened for inspection, with its final path resolved so that a
// reparse point cannot redirect the check.
class InspectedNode
{
public:
  explicit InspectedNode(const std::filesystem::path &location)
      : m_file(CreateFileW(
            location.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr
        ))
  {
  }
  InspectedNode(const InspectedNode &) = delete;
  InspectedNode &operator=(const InspectedNode &) = delete;

  bool valid() const
  {
    return m_file.valid();
  }
  HANDLE get() const
  {
    return m_file.get();
  }

  // Whether the opened handle still refers to the requested path.
  bool refersTo(const std::filesystem::path &location) const
  {
    std::array<wchar_t, 32768> finalPath{};
    const auto length = GetFinalPathNameByHandleW(
        m_file.get(), finalPath.data(), static_cast<DWORD>(finalPath.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS
    );
    if (!length || length >= finalPath.size())
      return false;
    const std::wstring expected = L"\\\\?\\" + location.native();
    return CompareStringOrdinal(
               finalPath.data(), static_cast<int>(length), expected.c_str(), static_cast<int>(expected.size()), TRUE
           ) == CSTR_EQUAL;
  }

  // Whether the node is a directory and not a reparse point.
  bool plainDirectory() const
  {
    BY_HANDLE_FILE_INFORMATION information{};
    if (!GetFileInformationByHandle(m_file.get(), &information))
      return false;
    return (information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
           (information.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
  }

private:
  FileHandle m_file;
};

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

// Whether the access control list grants the listed rights only to trusted
// principals.
//
// A denied entry never grants anything. An entry that only applies to children
// grants nothing on the object that carries it, so it is judged against the
// rights that its children would receive.
bool aceOnly(PACL acl, DWORD prohibited, DWORD inheritedProhibited, bool forNewChild, AccessPolicy policy)
{
  if (!acl || !IsValidAcl(acl))
    return false;

  bool safe = true;
  for (DWORD index = 0; index < acl->AceCount; ++index) {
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
      // An inherited grant comes from the volume's own policy. An explicit one
      // is what an attacker adds to seize the directory.
      if (policy == AccessPolicy::Strict || !(header->AceFlags & INHERITED_ACE)) {
        safe = false;
      }
    }
  }
  return safe;
}

// Whether the given node grants the listed rights only to trusted principals.
//
// The owner and the access control list are judged separately, so a diagnosis
// can tell which of the two turned a folder down.
bool protectedHandle(HANDLE handle, DWORD prohibited, DWORD inheritedProhibited, bool forNewChild, AccessPolicy policy)
{
  PSID owner = nullptr;
  PACL acl = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (GetSecurityInfo(
          handle, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr, &acl,
          nullptr, &descriptor
      ) != ERROR_SUCCESS)
    return false;

  const bool ownerOk = trustedPrincipal(owner);
  const bool acesOk = aceOnly(acl, prohibited, inheritedProhibited, forNewChild, policy);
  LocalFree(descriptor);
  if (diagnostics() && !(ownerOk && acesOk))
    std::wprintf(
        L"    [acl] owner=%s ace=%s policy=%d\n", ownerOk ? L"trusted" : L"UNTRUSTED", acesOk ? L"ok" : L"DENIED",
        static_cast<int>(policy)
    );
  return ownerOk && acesOk;
}

// Whether the payload subtree grants the listed rights only to trusted
// principals.
bool protectedTree(const std::filesystem::path &root, AccessPolicy policy)
{
  if (!std::filesystem::exists(root))
    return true;
  std::error_code error;
  auto iterator = std::filesystem::recursive_directory_iterator(root, error);
  const auto end = std::filesystem::recursive_directory_iterator();
  for (; !error && iterator != end; iterator.increment(error)) {
    const InspectedNode node(iterator->path());
    if (!node.valid() || !node.refersTo(iterator->path()))
      return false;
    if (!protectedDirectory(node.get(), kReplacementRights | kContentWriteRights, 0, false, policy)) {
      if (diagnostics())
        std::wprintf(L"    [acl] file %s turned down\n", iterator->path().c_str());
      return false;
    }
  }
  return !error;
}

} // namespace

bool trustedPrincipal(PSID sid)
{
  if (!sid)
    return false;
  if (IsWellKnownSid(sid, WinLocalSystemSid) || IsWellKnownSid(sid, WinBuiltinAdministratorsSid))
    return true;
  const PSID installer = trustedInstallerSid();
  return installer && EqualSid(sid, installer);
}

bool protectedDirectory(
    HANDLE handle, DWORD prohibited, DWORD inheritedProhibited, bool forNewChild, AccessPolicy policy
)
{
  return protectedHandle(handle, prohibited, inheritedProhibited, forNewChild, policy);
}

bool grantedRightsAreAcceptable(
    HANDLE handle, DWORD prohibited, DWORD inheritedProhibited, bool forNewChild, AccessPolicy policy
)
{
  PACL acl = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (GetSecurityInfo(
          handle, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &acl, nullptr, &descriptor
      ) != ERROR_SUCCESS)
    return false;
  const bool result = aceOnly(acl, prohibited, inheritedProhibited, forNewChild, policy);
  LocalFree(descriptor);
  return result;
}

bool protectedWriteHandle(HANDLE handle, AccessPolicy policy)
{
  BY_HANDLE_FILE_INFORMATION information{};
  if (!GetFileInformationByHandle(handle, &information) ||
      (information.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
      (information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
    return false;
  }
  return protectedHandle(handle, kReplacementRights | kContentWriteRights, 0, false, policy);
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
  std::vector<FileHandle> parents;
  constexpr DWORD changeDirectory = DELETE | WRITE_DAC | WRITE_OWNER | FILE_WRITE_ATTRIBUTES | FILE_WRITE_EA;
  constexpr DWORD writeTree = changeDirectory | FILE_DELETE_CHILD | FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY;
  for (size_t end = 3;;) {
    const std::wstring path = L"\\\\?\\" + root.substr(0, end);
    FileHandle directory(CreateFileW(
        path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr
    ));
    if (!directory.valid()) {
      const DWORD error = GetLastError();
      // The install root does not exist yet, so the installer has to create it.
      // The parent decides whether that is safe.
      //
      // The parent is judged the same way as an ancestor above: an inherited
      // grant is the volume's policy and is accepted, an explicit one is
      // refused. A "Program Files" on a non-system volume inherits its access
      // control list from the volume root, and that must not stop a fresh
      // install there any more than it stops an upgrade.
      return !existingProduct && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) && !parents.empty() &&
             protectedDirectory(parents.back().get(), writeTree, writeTree, true, AccessPolicy::InheritedGrantsOnly);
    }
    BY_HANDLE_FILE_INFORMATION info{};
    std::array<wchar_t, kPathLimit> canonical;
    if (!GetFileInformationByHandle(directory.get(), &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != FILE_ATTRIBUTE_DIRECTORY)
      return false;
    const DWORD count = GetFinalPathNameByHandleW(
        directory.get(), canonical.data(), static_cast<DWORD>(canonical.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS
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
    //
    // A fresh install on a non-system volume has the same ancestors as an
    // upgrade there: a "Program Files" whose access control list comes from the
    // volume root and grants Authenticated Users write access. Refusing it
    // would leave those users without any way to install at all, which is the
    // same dead end the upgrade path already refuses to create. The ancestors
    // are therefore judged the same way in both cases: only their owner has to
    // be trusted, and an inherited grant is accepted while an explicit one is
    // refused.
    //
    // The leaf is where this product's payload lands.
    //
    // An upgrade reuses the folder the previous product installed into, so an
    // explicit write grant there is refused: that is what an attacker adds to
    // make the installer write into a location they control. A grant inherited
    // from the parent is the volume's policy and the installer replaces it with
    // the component permissions a few actions later.
    //
    // A fresh install either creates the leaf or takes over an empty one the
    // user made beforehand. Either way the installer applies the component
    // permissions to it, so an inherited grant is replaced rather than kept,
    // and it is accepted for the same reason. An explicit grant is refused in
    // both cases: that is the attacker's own doing and no later action removes
    // it.
    const AccessPolicy policy = leaf ? AccessPolicy::InheritedGrantsOnly : AccessPolicy::OwnerOnly;
    if (!protectedDirectory(directory.get(), prohibited, leaf ? writeTree : 0, false, policy))
      return false;
    if (leaf)
      return existingProduct || emptyDirectory(path);
    parents.push_back(std::move(directory));
    const auto separator = root.find(L'\\', end == 3 ? end : end + 1);
    end = separator == std::wstring::npos ? root.size() : separator;
  }
}

bool trustedInstallRoot(const std::filesystem::path &root, bool allowMissing)
{
  const auto drive = root.root_path();
  if (!root.is_absolute() || drive.native().size() != 3 || root == drive ||
      GetDriveTypeW(drive.c_str()) != DRIVE_FIXED) {
    return false;
  }
  DWORD capabilities = 0;
  if (!GetVolumeInformationW(drive.c_str(), nullptr, 0, nullptr, nullptr, &capabilities, nullptr, 0) ||
      (capabilities & FILE_PERSISTENT_ACLS) == 0) {
    return false;
  }

  // Inspect from the drive root down, so an earlier reparse point cannot
  // redirect a later inspection.
  //
  // The volume root and the ancestors of the install root belong to the
  // volume, not to this product. A volume that grants ordinary users write
  // access at its root is ordinary on Windows, so only their owner is
  // judged. What protects the product is the install root itself and the
  // component permissions the installer writes there afterwards.
  const InspectedNode volume(drive);
  bool valid = volume.valid() && volume.plainDirectory() && volume.refersTo(drive) &&
               protectedDirectory(volume.get(), kReplacementRights, 0, false, AccessPolicy::OwnerOnly);
  std::filesystem::path current = drive;
  for (const auto &part : root.relative_path()) {
    if (!valid || part == L"..") {
      valid = false;
      break;
    }
    const auto child = current / part;
    const auto attributes = GetFileAttributesW(child.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
      const auto error = GetLastError();
      // If the child still has to be created, an ordinary user must not be
      // able to get there first and substitute a junction or directory.
      const InspectedNode parent(current);
      valid = allowMissing && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) && parent.valid() &&
              protectedDirectory(
                  parent.get(), kReplacementRights | kContentWriteRights, 0, true, AccessPolicy::InheritedGrantsOnly
              );
      break;
    }
    current = child;
    const InspectedNode node(child);
    // The install root itself belongs to this product, so it has to meet the
    // same bar as the install root guard applies: an explicit write grant is
    // refused, an inherited one is the volume's policy.
    const bool leaf = current == root;
    const AccessPolicy policy = leaf ? AccessPolicy::InheritedGrantsOnly : AccessPolicy::OwnerOnly;
    valid = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 && node.valid() && node.plainDirectory() &&
            node.refersTo(child) &&
            protectedDirectory(node.get(), kReplacementRights | kContentWriteRights, 0, false, policy);
    if (!valid && diagnostics())
      std::wprintf(L"    [acl] node %s turned down (leaf=%d)\n", child.c_str(), leaf ? 1 : 0);
  }

  for (const auto *directory : {L"bin", L"plugins", L"translations", L"licenses", L"resources"}) {
    if (valid && !protectedTree(root / directory, AccessPolicy::InheritedGrantsOnly))
      valid = false;
  }
  return valid;
}

} // namespace synergy::msi
