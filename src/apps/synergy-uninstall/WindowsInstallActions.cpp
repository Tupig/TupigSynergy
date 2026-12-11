/*
 * SPDX-License-Identifier: MIT
 */

#include <windows.h>

#include <aclapi.h>
#include <msi.h>
#include <msiquery.h>
#include <objbase.h>
#include <sddl.h>
#include <shlobj.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace {
using std::filesystem::path;
constexpr auto kProductDirectory = L"TuPig Synergy";
constexpr auto kUpgradeCode = L"{027D1C8A-E7A5-4754-BB93-B2D45BFDBDC8}";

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

UINT reportInstallFailure(MSIHANDLE install, const wchar_t *message, INSTALLMESSAGE severity = INSTALLMESSAGE_ERROR)
{
  const MSIHANDLE record = MsiCreateRecord(0);
  if (record) {
    MsiRecordSetStringW(record, 0, message);
    MsiProcessMessage(install, severity, record);
    MsiCloseHandle(record);
  }
  return ERROR_INSTALL_FAILURE;
}

bool isPrivilegedIdentity(PSID sid, PSID trustedInstaller)
{
  return sid != nullptr &&
         (IsWellKnownSid(sid, WinLocalSystemSid) || IsWellKnownSid(sid, WinBuiltinAdministratorsSid) ||
          (trustedInstaller && EqualSid(sid, trustedInstaller)));
}

bool trustedDacl(PACL acl, PSID owner, PSID trustedInstaller, DWORD deniedRights, bool checkInheritance)
{
  if (!acl || !isPrivilegedIdentity(owner, trustedInstaller)) {
    return false;
  }
  for (DWORD i = 0; i < acl->AceCount; ++i) {
    void *entry = nullptr;
    if (!GetAce(acl, i, &entry)) {
      return false;
    }
    const auto *header = static_cast<const ACE_HEADER *>(entry);
    const bool inheritOnly = (header->AceFlags & INHERIT_ONLY_ACE) != 0;
    if ((inheritOnly && !checkInheritance) || header->AceType == ACCESS_DENIED_ACE_TYPE) {
      continue;
    }
    if (header->AceType != ACCESS_ALLOWED_ACE_TYPE) {
      return false;
    }
    auto *allow = static_cast<ACCESS_ALLOWED_ACE *>(entry);
    auto *sid = &allow->SidStart;
    // A child created below a protected directory is owned by its elevated
    // creator. The default Program Files ACL includes this inheritance rule.
    const bool elevatedCreator = inheritOnly && checkInheritance && IsWellKnownSid(sid, WinCreatorOwnerSid);
    if ((allow->Mask & deniedRights) != 0 && !elevatedCreator && !isPrivilegedIdentity(sid, trustedInstaller)) {
      return false;
    }
  }
  return true;
}

bool trustedHandle(HANDLE file, PSID trustedInstaller, bool checkContents, bool checkInheritance = false)
{
  BY_HANDLE_FILE_INFORMATION information{};
  if (!GetFileInformationByHandle(file, &information) ||
      (information.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
    return false;
  }
  const bool directory = (information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  if (!checkContents && !directory) {
    return false;
  }

  PSID owner = nullptr;
  PACL acl = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  const auto status = GetSecurityInfo(
      file, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr, &acl, nullptr,
      &descriptor
  );
  constexpr DWORD kReplacementRights =
      DELETE | WRITE_DAC | WRITE_OWNER | FILE_DELETE_CHILD | FILE_WRITE_ATTRIBUTES | GENERIC_ALL | GENERIC_WRITE;
  constexpr DWORD kContentWriteRights = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA;
  const bool trusted =
      status == ERROR_SUCCESS &&
      trustedDacl(
          acl, owner, trustedInstaller, kReplacementRights | (checkContents ? kContentWriteRights : 0), checkInheritance
      );
  LocalFree(descriptor);
  return trusted;
}

bool trustedNode(const path &location, PSID trustedInstaller, bool checkContents, bool checkInheritance = false)
{
  const FileHandle file(CreateFileW(
      location.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr
  ));
  if (file.valid()) {
    std::array<wchar_t, 32768> finalPath{};
    const auto finalLength = GetFinalPathNameByHandleW(
        file.get(), finalPath.data(), static_cast<DWORD>(finalPath.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS
    );
    const std::wstring expected = L"\\\\?\\" + location.native();
    if (!finalLength || finalLength >= finalPath.size() ||
        CompareStringOrdinal(
            finalPath.data(), static_cast<int>(finalLength), expected.c_str(), static_cast<int>(expected.size()), TRUE
        ) != CSTR_EQUAL) {
      return false;
    }
    return trustedHandle(file.get(), trustedInstaller, checkContents, checkInheritance);
  }
  const auto error = GetLastError();
  return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

bool trustedTree(const path &root, PSID trustedInstaller)
{
  if (!trustedNode(root, trustedInstaller, true)) {
    return false;
  }
  std::error_code error;
  if (!std::filesystem::exists(root, error)) {
    return !error;
  }
  auto iterator = std::filesystem::recursive_directory_iterator(root, error);
  const auto end = std::filesystem::recursive_directory_iterator();
  for (; !error && iterator != end; iterator.increment(error)) {
    if (!trustedNode(iterator->path(), trustedInstaller, true)) {
      return false;
    }
  }
  return !error;
}

std::optional<path> transactionInstallRoot(MSIHANDLE install)
{
  std::wstring target(32768, L'\0');
  DWORD size = static_cast<DWORD>(target.size());
  if (MsiGetTargetPathW(install, L"INSTALL_ROOT", target.data(), &size) != ERROR_SUCCESS || !size ||
      size >= target.size()) {
    return std::nullopt;
  }
  target.resize(size);
  const path normalized = path(target).lexically_normal();
  const path root = normalized.has_filename() ? normalized : normalized.parent_path();
  return root.empty() ? std::nullopt : std::optional<path>(root);
}

bool samePath(const path &left, const path &right)
{
  const auto leftText = left.native();
  const auto rightText = right.native();
  return CompareStringOrdinal(
             leftText.c_str(), static_cast<int>(leftText.size()), rightText.c_str(), static_cast<int>(rightText.size()),
             TRUE
         ) == CSTR_EQUAL;
}

bool trustedInstallRoot(const path &root, bool allowMissing = false)
{
  const path drive = root.root_path();
  if (!root.is_absolute() || drive.native().size() != 3 || root == drive ||
      GetDriveTypeW(drive.c_str()) != DRIVE_FIXED) {
    return false;
  }
  DWORD capabilities = 0;
  if (!GetVolumeInformationW(drive.c_str(), nullptr, 0, nullptr, nullptr, &capabilities, nullptr, 0) ||
      (capabilities & FILE_PERSISTENT_ACLS) == 0) {
    return false;
  }

  PSID trustedInstaller = nullptr;
  ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464", &trustedInstaller);
  // Inspect from the drive root down, so an earlier reparse point cannot
  // redirect a later inspection.
  bool valid = trustedNode(drive, trustedInstaller, false);
  path current = drive;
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
      valid = allowMissing && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) &&
              trustedNode(current, trustedInstaller, true, true);
      break;
    }
    current = child;
    valid = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 && trustedNode(current, trustedInstaller, current == root);
  }

  for (const auto *directory : {L"bin", L"plugins", L"translations", L"licenses", L"resources"}) {
    if (valid && !trustedTree(root / directory, trustedInstaller)) {
      valid = false;
    }
  }
  LocalFree(trustedInstaller);
  return valid;
}

bool trustedInstallRoot(MSIHANDLE install)
{
  const auto root = transactionInstallRoot(install);
  return root && trustedInstallRoot(*root, true);
}

std::wstring installerProperty(MSIHANDLE install, const wchar_t *key)
{
  std::wstring value(32768, L'\0');
  DWORD length = static_cast<DWORD>(value.size());
  if (MsiGetPropertyW(install, key, value.data(), &length) != ERROR_SUCCESS || length >= value.size()) {
    return {};
  }
  value.resize(length);
  return value;
}

path registeredRoot(const std::wstring &productCode)
{
  std::wstring location(32768, L'\0');
  DWORD size = static_cast<DWORD>(location.size());
  if (MsiGetProductInfoExW(
          productCode.c_str(), nullptr, MSIINSTALLCONTEXT_MACHINE, INSTALLPROPERTY_INSTALLLOCATION, location.data(),
          &size
      ) != ERROR_SUCCESS ||
      size >= location.size()) {
    return {};
  }
  location.resize(size);
  const path root = path(location).lexically_normal();
  const auto directory = root.has_filename() ? root : root.parent_path();
  return directory.is_absolute() ? directory : path{};
}

bool isRelatedProduct(const std::wstring &productCode)
{
  for (DWORD index = 0;; ++index) {
    std::array<wchar_t, 39> candidate{};
    if (MsiEnumRelatedProductsW(kUpgradeCode, 0, index, candidate.data()) != ERROR_SUCCESS) {
      return false;
    }
    if (CompareStringOrdinal(productCode.c_str(), -1, candidate.data(), -1, TRUE) == CSTR_EQUAL) {
      return true;
    }
  }
}

path knownFolder(REFKNOWNFOLDERID identity)
{
  PWSTR value = nullptr;
  if (FAILED(SHGetKnownFolderPath(identity, KF_FLAG_DONT_VERIFY, nullptr, &value))) {
    return {};
  }
  path folder(value);
  CoTaskMemFree(value);
  return folder;
}

bool plainFilePath(const path &location);

enum class DataRemovalSelectionFailure
{
  None,
  UnrelatedProduct,
  RegisteredRoot,
  TargetMismatch,
  VolumeRoot,
  UnprotectedRoot,
  CandidateEnumeration
};

bool registeredLocalProfiles(std::set<path> &profiles)
{
  HKEY profileList = nullptr;
  if (RegOpenKeyExW(
          HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList", 0,
          KEY_READ | KEY_WOW64_64KEY, &profileList
      ) != ERROR_SUCCESS) {
    return false;
  }

  auto status = ERROR_SUCCESS;
  for (DWORD index = 0; status == ERROR_SUCCESS; ++index) {
    std::array<wchar_t, 256> account{};
    DWORD accountLength = static_cast<DWORD>(account.size());
    status = RegEnumKeyExW(profileList, index, account.data(), &accountLength, nullptr, nullptr, nullptr, nullptr);
    if (status != ERROR_SUCCESS) {
      break;
    }
    PSID identity = nullptr;
    if (!ConvertStringSidToSidW(account.data(), &identity)) {
      continue;
    }
    LocalFree(identity);

    std::array<wchar_t, 32768> image{};
    DWORD imageSize = static_cast<DWORD>(sizeof(image));
    if (RegGetValueW(
            profileList, account.data(), L"ProfileImagePath", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr,
            image.data(), &imageSize
        ) == ERROR_SUCCESS) {
      const auto normalized = path(image.data()).lexically_normal();
      if (plainFilePath(normalized)) {
        profiles.insert(normalized);
      }
    }
  }
  RegCloseKey(profileList);
  return status == ERROR_NO_MORE_ITEMS;
}

void addKnownSettings(std::set<path> &files, const path &directory)
{
  for (const auto *name : {
           L"TuPig Synergy.conf",
           L"TuPig Synergy.extra.conf",
           L"TuPig Synergy.conf.legacy.bak",
           L"TuPig Synergy.state",
           L"synergy-server.conf",
           L"synergy-daemon.ipc-token",
           L"synergy-core.ipc-token",
           L"synergy-gui.ipc-token",
           L"tls/synergy.pem",
           L"tls/trusted-clients",
           L"tls/trusted-servers",
       }) {
    files.insert(directory / name);
  }
}

void addKnownLogs(std::set<path> &files, const path &directory)
{
  for (const auto *name : {L"synergy.log", L"synergy.log.1", L"synergy-daemon.log", L"synergy-daemon.log.1"}) {
    files.insert(directory / name);
  }
}

bool addInstalledAccountFiles(std::set<path> &files, const path &directory, bool logs)
{
  std::error_code error;
  if (!std::filesystem::exists(directory, error)) {
    return !error;
  }
  for (auto entry = std::filesystem::directory_iterator(directory, error);
       !error && entry != std::filesystem::directory_iterator(); entry.increment(error)) {
    PSID identity = nullptr;
    if (ConvertStringSidToSidW(entry->path().filename().c_str(), &identity)) {
      LocalFree(identity);
      if (logs) {
        addKnownLogs(files, entry->path());
      } else {
        addKnownSettings(files, entry->path());
      }
    }
  }
  return !error;
}

bool selectedFiles(MSIHANDLE install, std::set<path> &files, DataRemovalSelectionFailure &failure)
{
  const auto predecessor = installerProperty(install, L"WIX_UPGRADE_DETECTED");
  const bool fullUninstall =
      installerProperty(install, L"SYNERGY_REMOVE_DATA") == L"1" && installerProperty(install, L"REMOVE") == L"ALL";
  const auto productCode = fullUninstall ? installerProperty(install, L"ProductCode") : predecessor;
  if (!isRelatedProduct(productCode)) {
    failure = DataRemovalSelectionFailure::UnrelatedProduct;
    return false;
  }
  const auto root = registeredRoot(productCode);
  if (root.empty()) {
    failure = DataRemovalSelectionFailure::RegisteredRoot;
    return false;
  }
  const auto target = transactionInstallRoot(install);
  if (!target || !samePath(*target, root)) {
    failure = DataRemovalSelectionFailure::TargetMismatch;
    return false;
  }
  if (root == root.root_path()) {
    failure = DataRemovalSelectionFailure::VolumeRoot;
    return false;
  }
  if (!trustedInstallRoot(root)) {
    failure = DataRemovalSelectionFailure::UnprotectedRoot;
    return false;
  }

  if (fullUninstall) {
    addKnownSettings(files, root / L"user/service");
    addKnownSettings(files, root / L"user/shared");
    for (const auto *name : {L"core.conf", L"server.conf", L"synergy.pem"}) {
      files.insert(root / L"user/shared/service-input" / name);
    }
    addKnownLogs(files, root / L"logs/service");
    const bool selected = addInstalledAccountFiles(files, root / L"user/accounts", false) &&
                          addInstalledAccountFiles(files, root / L"logs/accounts", true);
    if (!selected) {
      failure = DataRemovalSelectionFailure::CandidateEnumeration;
    }
    return selected;
  }

  std::error_code error;
  if (std::filesystem::exists(root / L"bin/synergy.install", error)) {
    return true; // Later upgrades retain the new data layout.
  }
  const auto programData = knownFolder(FOLDERID_ProgramData);
  const auto profile = knownFolder(FOLDERID_Profile);
  const auto windows = knownFolder(FOLDERID_Windows);
  if (error || programData.empty() || profile.empty() || windows.empty()) {
    failure = DataRemovalSelectionFailure::CandidateEnumeration;
    return false;
  }
  // Do not follow filenames found in settings. The original user-selected
  // config, certificate, transfer and export locations stay intact.
  for (const auto &directory : {
           root,
           programData / kProductDirectory,
           windows / L"System32/config/systemprofile/AppData/Roaming" / kProductDirectory,
       }) {
    addKnownSettings(files, directory);
    addKnownLogs(files, directory);
  }
  std::set<path> profiles{profile};
  if (!registeredLocalProfiles(profiles)) {
    failure = DataRemovalSelectionFailure::CandidateEnumeration;
    return false;
  }
  for (const auto &registeredProfile : profiles) {
    const auto directory = registeredProfile / L"AppData/Roaming" / kProductDirectory;
    addKnownSettings(files, directory);
    addKnownLogs(files, directory);
    files.insert(registeredProfile / L"AppData/Local/TuPig Synergy.state");
    files.insert(registeredProfile / L"AppData/Local/State/TuPig Synergy.state");
  }
  // A generic log directly under a home directory is also used by other
  // Synergy products. Its basename cannot identify it as this app's data.
  return true;
}

bool plainFilePath(const path &location)
{
  const auto drive = location.root_path();
  const auto &value = location.native();
  return location.is_absolute() && drive.native().size() == 3 && location.lexically_normal() == location &&
         value.find_first_of(L"\r\n", 3) == std::wstring::npos && value.find(L':', 3) == std::wstring::npos &&
         GetDriveTypeW(drive.c_str()) == DRIVE_FIXED;
}

enum class DataRemovalFailure
{
  None,
  CadDecode,
  BackupCreate,
  BackupOpen,
  BackupProtection,
  SourceParent,
  SourceOpen,
  SourceIdentity,
  TargetParent,
  RenameAccess,
  RenameInvalid,
  RenameOther,
  Cleanup
};

class PinnedParent
{
public:
  explicit PinnedParent(const path &item)
  {
    if (!plainFilePath(item)) {
      return;
    }
    auto directory = item.root_path();
    const auto lock = [&](const auto &part) {
      auto handle = std::make_unique<FileHandle>(CreateFileW(
          part.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr
      ));
      if (!handle->valid()) {
        const auto error = GetLastError();
        m_missing = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        return false;
      }
      BY_HANDLE_FILE_INFORMATION info{};
      if (!GetFileInformationByHandle(handle->get(), &info) ||
          (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
          (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return false;
      }
      m_handles.push_back(std::move(handle));
      return true;
    };
    if (!lock(directory)) {
      return;
    }
    for (const auto &part : item.parent_path().relative_path()) {
      directory /= part;
      if (!lock(directory)) {
        return;
      }
    }
    m_valid = true;
  }

  bool missing() const
  {
    return m_missing;
  }
  bool valid() const
  {
    return m_valid;
  }

private:
  std::vector<std::unique_ptr<FileHandle>> m_handles;
  bool m_missing = false;
  bool m_valid = false;
};

bool renameKnownFile(const path &source, const path &target, DataRemovalFailure &failure)
{
  const PinnedParent from(source);
  if (!from.valid()) {
    if (from.missing()) {
      return true;
    }
    failure = DataRemovalFailure::SourceParent;
    return false;
  }
  const FileHandle file(CreateFileW(
      source.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT, nullptr
  ));
  if (!file.valid()) {
    if (GetLastError() == ERROR_FILE_NOT_FOUND) {
      return true;
    }
    failure = DataRemovalFailure::SourceOpen;
    return false;
  }
  BY_HANDLE_FILE_INFORMATION info{};
  if (!GetFileInformationByHandle(file.get(), &info) || info.nNumberOfLinks != 1 ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) {
    failure = DataRemovalFailure::SourceIdentity;
    return false;
  }
  const PinnedParent to(target);
  if (!to.valid()) {
    failure = DataRemovalFailure::TargetParent;
    return false;
  }
  // Use the fully qualified Win32 form while both ancestor chains remain pinned.
  auto destination = target;
  const auto &name = destination.make_preferred().native();
  const auto nameBytes = name.size() * sizeof(wchar_t);
  const auto size = offsetof(FILE_RENAME_INFO, FileName) + nameBytes + sizeof(wchar_t);
  auto buffer = std::make_unique<std::byte[]>(size);
  auto *details = reinterpret_cast<FILE_RENAME_INFO *>(buffer.get());
  details->ReplaceIfExists = FALSE;
  details->RootDirectory = nullptr;
  details->FileNameLength = static_cast<DWORD>(nameBytes);
  std::memcpy(details->FileName, name.c_str(), nameBytes + sizeof(wchar_t));
  // Keep the original file ACL for rollback. The staged directory permits
  // access only to SYSTEM and Administrators. Refuse replacement on rollback.
  if (SetFileInformationByHandle(file.get(), FileRenameInfo, details, static_cast<DWORD>(size))) {
    return true;
  }
  switch (GetLastError()) {
  case ERROR_ACCESS_DENIED:
  case ERROR_SHARING_VIOLATION:
    failure = DataRemovalFailure::RenameAccess;
    break;
  case ERROR_INVALID_PARAMETER:
    failure = DataRemovalFailure::RenameInvalid;
    break;
  default:
    failure = DataRemovalFailure::RenameOther;
    break;
  }
  return false;
}

struct PendingRemoval
{
  std::wstring id;
  std::vector<path> files;
};

std::optional<PendingRemoval> decodeRemoval(MSIHANDLE install, DataRemovalFailure &failure)
{
  const auto data = installerProperty(install, L"CustomActionData");
  const auto separator = data.find(L'\n');
  if (separator != 38) {
    failure = DataRemovalFailure::CadDecode;
    return std::nullopt;
  }
  PendingRemoval out{data.substr(0, separator), {}};
  GUID identity{};
  if (FAILED(CLSIDFromString(out.id.c_str(), &identity))) {
    failure = DataRemovalFailure::CadDecode;
    return std::nullopt;
  }
  for (std::size_t begin = separator + 1; begin < data.size();) {
    const auto end = data.find(L'\n', begin);
    const path file(data.substr(begin, end == std::wstring::npos ? data.size() - begin : end - begin));
    if (!plainFilePath(file)) {
      failure = DataRemovalFailure::CadDecode;
      return std::nullopt;
    }
    out.files.push_back(file);
    if (end == std::wstring::npos) {
      break;
    }
    begin = end + 1;
  }
  return out;
}

path backupRoot(const path &file, const PendingRemoval &removal)
{
  auto volume = file.root_path().native();
  volume[0] = static_cast<wchar_t>(std::towupper(volume[0]));
  return path(volume) / (L"TuPigSynergy-Setup-" + removal.id);
}

bool createBackup(const path &location)
{
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
          L"O:SYD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &descriptor, nullptr
      )) {
    return false;
  }
  SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
  const bool created = CreateDirectoryW(location.c_str(), &attributes);
  LocalFree(descriptor);
  return created;
}

void removeEmptyDataDirectory(const path &directory)
{
  const PinnedParent parent(directory);
  if (!parent.valid()) {
    return;
  }
  const FileHandle handle(CreateFileW(
      directory.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr
  ));
  BY_HANDLE_FILE_INFORMATION information{};
  if (!handle.valid() || !GetFileInformationByHandle(handle.get(), &information) ||
      (information.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
      (information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
    return;
  }
  // Windows refuses to remove a nonempty directory. Leave any unrecognized
  // files and directories (including any externally chosen export) alone.
  FILE_DISPOSITION_INFO remove{TRUE};
  SetFileInformationByHandle(handle.get(), FileDispositionInfo, &remove, sizeof(remove));
}

void removeEmptyDataDirectories(const std::vector<path> &files)
{
  std::set<path, std::greater<>> directories;
  for (const auto &file : files) {
    auto parent = file.parent_path();
    for (const auto *group : {L"tls", L"service-input"}) {
      if (parent.filename() == group) {
        directories.insert(parent);
        parent = parent.parent_path();
      }
    }
    if (parent.parent_path().filename() == L"accounts" || parent.filename() == L"shared" ||
        parent.filename() == L"service" || parent.filename() == kProductDirectory) {
      directories.insert(parent);
    }
    if (parent.parent_path().filename() == L"accounts") {
      directories.insert(parent.parent_path());
      directories.insert(parent.parent_path().parent_path());
    } else if (parent.filename() == L"shared" || parent.filename() == L"service") {
      directories.insert(parent.parent_path());
    }
  }
  for (const auto &directory : directories) {
    removeEmptyDataDirectory(directory);
  }
}

// Legacy (pre-bin) installs kept every application-owned file directly in
// %ProgramData%. The current layout reads machine-wide settings from
// <install-root>\user\shared, so an upgrade must bring the old files forward.
// Copy only the known set, never overwrite a file the new layout already owns,
// and leave the source untouched: the old uninstaller still needs it and a
// failed upgrade must not lose the user's configuration.
bool copyLegacyFile(const path &source, const path &destination)
{
  std::error_code error;
  if (!std::filesystem::is_regular_file(source, error) || error) {
    return true; // Nothing to migrate for this entry.
  }
  if (std::filesystem::exists(destination, error) && !error) {
    return true; // The new layout already has newer data; a retry must not clobber it.
  }
  return CopyFileW(source.c_str(), destination.c_str(), TRUE) != 0;
}

bool createProtectedDirectory(const path &directory, PSECURITY_ATTRIBUTES attributes)
{
  if (CreateDirectoryW(directory.c_str(), attributes)) {
    return true;
  }
  return GetLastError() == ERROR_ALREADY_EXISTS;
}

bool migrateLegacyDirectory(const path &source, const path &destination)
{
  std::error_code error;
  if (!std::filesystem::exists(source, error) || error) {
    return true;
  }
  // Create the destination with the same protected ACL the MSI declares for
  // <install-root>\user\shared: SYSTEM and Administrators fully control it,
  // interactive users only read. The daemon later grants the console user
  // write access to the shared settings, so the GUI can persist changes.
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
          L"O:SYD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;IU)", SDDL_REVISION_1, &descriptor, nullptr
      )) {
    return false;
  }
  SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
  bool ok = createProtectedDirectory(destination, &attributes);

  for (const auto *name : {
           L"TuPig Synergy.conf",
           L"TuPig Synergy.extra.conf",
           L"synergy-server.conf",
           L"synergy-daemon.ipc-token",
           L"synergy-core.ipc-token",
           L"synergy-gui.ipc-token",
           L"tls/synergy.pem",
           L"tls/trusted-clients",
           L"tls/trusted-servers",
       }) {
    if (!ok) {
      break;
    }
    const path relative(name);
    if (relative.has_parent_path() && !createProtectedDirectory(destination / relative.parent_path(), &attributes)) {
      ok = false;
      break;
    }
    ok = copyLegacyFile(source / relative, destination / relative);
  }
  LocalFree(descriptor);
  return ok;
}

enum class RemovalPhase
{
  Stage,
  Restore,
  Commit
};

bool applyRemoval(const PendingRemoval &removal, RemovalPhase phase, DataRemovalFailure &failure)
{
  std::set<path> handled;
  bool succeeded = true;
  for (std::size_t index = 0; index < removal.files.size(); ++index) {
    const auto &source = removal.files[index];
    const auto backup = backupRoot(source, removal);
    const auto staged = backup / std::to_wstring(index);
    if (handled.insert(backup).second && phase == RemovalPhase::Stage && !createBackup(backup)) {
      failure = DataRemovalFailure::BackupCreate;
      return false;
    }
    const FileHandle backupDirectory(CreateFileW(
        backup.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr
    ));
    if (!backupDirectory.valid()) {
      const auto error = GetLastError();
      if (phase != RemovalPhase::Stage && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)) {
        continue;
      }
      failure = DataRemovalFailure::BackupOpen;
      return false;
    }
    if (!trustedHandle(backupDirectory.get(), nullptr, true)) {
      failure = DataRemovalFailure::BackupProtection;
      return false;
    }
    if (phase == RemovalPhase::Stage) {
      if (!renameKnownFile(source, staged, failure)) {
        return false;
      }
    } else if (phase == RemovalPhase::Restore) {
      DataRemovalFailure current = DataRemovalFailure::None;
      if (!renameKnownFile(staged, source, current)) {
        succeeded = false;
        if (failure == DataRemovalFailure::None) {
          failure = current;
        }
      }
    } else if (!DeleteFileW(staged.c_str())) {
      const auto error = GetLastError();
      if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
        succeeded = false;
        if (failure == DataRemovalFailure::None) {
          failure = DataRemovalFailure::Cleanup;
        }
      }
    }
  }
  if (phase != RemovalPhase::Stage) {
    for (const auto &backup : handled) {
      const FileHandle directory(CreateFileW(
          backup.c_str(), DELETE | READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr
      ));
      if (!directory.valid()) {
        const auto error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
          succeeded = false;
          if (failure == DataRemovalFailure::None) {
            failure = DataRemovalFailure::Cleanup;
          }
        }
        continue;
      }
      FILE_DISPOSITION_INFO remove{TRUE};
      if (!trustedHandle(directory.get(), nullptr, true) ||
          !SetFileInformationByHandle(directory.get(), FileDispositionInfo, &remove, sizeof(remove))) {
        succeeded = false;
        if (failure == DataRemovalFailure::None) {
          failure = DataRemovalFailure::Cleanup;
        }
      }
    }
  }
  if (phase == RemovalPhase::Commit) {
    removeEmptyDataDirectories(removal.files);
  }
  return succeeded;
}

UINT cleanupError(MSIHANDLE install, INSTALLMESSAGE severity = INSTALLMESSAGE_ERROR)
{
  return reportInstallFailure(
      install,
      PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE
          ? L"无法安全处理 TuPig Synergy 的旧数据。请关闭应用及服务后重试，并检查安装日志。"
          : L"TuPig Synergy data could not be moved safely. Close the application and service and check the installer "
            L"log.",
      severity
  );
}

UINT prepareError(MSIHANDLE install, const wchar_t *reason)
{
  if (const MSIHANDLE record = MsiCreateRecord(0)) {
    MsiRecordSetStringW(record, 0, reason);
    MsiProcessMessage(install, INSTALLMESSAGE_INFO, record);
    MsiCloseHandle(record);
  }
  return cleanupError(install);
}

const wchar_t *selectionFailureReason(DataRemovalSelectionFailure failure)
{
  switch (failure) {
  case DataRemovalSelectionFailure::UnrelatedProduct:
    return L"DATA_REMOVAL_PREPARE_REJECT:unrelated-product";
  case DataRemovalSelectionFailure::RegisteredRoot:
    return L"DATA_REMOVAL_PREPARE_REJECT:registered-root";
  case DataRemovalSelectionFailure::TargetMismatch:
    return L"DATA_REMOVAL_PREPARE_REJECT:target-mismatch";
  case DataRemovalSelectionFailure::VolumeRoot:
    return L"DATA_REMOVAL_PREPARE_REJECT:volume-root";
  case DataRemovalSelectionFailure::UnprotectedRoot:
    return L"DATA_REMOVAL_PREPARE_REJECT:unprotected-root";
  case DataRemovalSelectionFailure::CandidateEnumeration:
    return L"DATA_REMOVAL_PREPARE_REJECT:candidate-enumeration";
  case DataRemovalSelectionFailure::None:
    return L"DATA_REMOVAL_PREPARE_REJECT:selection";
  }
  return L"DATA_REMOVAL_PREPARE_REJECT:selection";
}

const wchar_t *dataRemovalFailureReason(DataRemovalFailure failure)
{
  switch (failure) {
  case DataRemovalFailure::CadDecode:
    return L"cad-decode";
  case DataRemovalFailure::BackupCreate:
    return L"backup-create";
  case DataRemovalFailure::BackupOpen:
    return L"backup-open";
  case DataRemovalFailure::BackupProtection:
    return L"backup-protection";
  case DataRemovalFailure::SourceParent:
    return L"source-parent";
  case DataRemovalFailure::SourceOpen:
    return L"source-open";
  case DataRemovalFailure::SourceIdentity:
    return L"source-identity";
  case DataRemovalFailure::TargetParent:
    return L"target-parent";
  case DataRemovalFailure::RenameAccess:
    return L"rename-access";
  case DataRemovalFailure::RenameInvalid:
    return L"rename-invalid";
  case DataRemovalFailure::RenameOther:
    return L"rename-other";
  case DataRemovalFailure::Cleanup:
    return L"cleanup";
  case DataRemovalFailure::None:
    return L"unknown";
  }
  return L"unknown";
}

UINT removalError(MSIHANDLE install, RemovalPhase phase, DataRemovalFailure failure)
{
  const wchar_t *prefix = L"DATA_REMOVAL_STAGE_REJECT:";
  if (phase == RemovalPhase::Restore) {
    prefix = L"DATA_REMOVAL_ROLLBACK_REJECT:";
  } else if (phase == RemovalPhase::Commit) {
    prefix = L"DATA_REMOVAL_COMMIT_REJECT:";
  }
  const std::wstring label = std::wstring(prefix) + dataRemovalFailureReason(failure);
  if (const MSIHANDLE record = MsiCreateRecord(0)) {
    MsiRecordSetStringW(record, 0, label.c_str());
    MsiProcessMessage(install, INSTALLMESSAGE_INFO, record);
    MsiCloseHandle(record);
  }
  return cleanupError(install, phase == RemovalPhase::Commit ? INSTALLMESSAGE_WARNING : INSTALLMESSAGE_ERROR);
}

UINT runRemoval(MSIHANDLE install, RemovalPhase phase)
{
  DataRemovalFailure failure = DataRemovalFailure::None;
  const auto pending = decodeRemoval(install, failure);
  if (pending && applyRemoval(*pending, phase, failure)) {
    return ERROR_SUCCESS;
  }
  // Once commit discards some rollback files, an error cannot safely rewind
  // the whole transaction. Report any remaining protected backup in MSI logs.
  return removalError(install, phase, failure);
}
} // namespace

extern "C" __declspec(dllexport) UINT WINAPI ValidateInstallRoot(MSIHANDLE install)
{
  if (trustedInstallRoot(install)) {
    return ERROR_SUCCESS;
  }
  return reportInstallFailure(
      install, PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE
                   ? L"请选择本地磁盘上受 Windows 权限保护的安装文件夹。仅管理员可修改安装目录。"
                   : L"Choose an installation folder on a local drive with Windows permissions. Only administrators "
                     L"may modify the installation directory."
  );
}

extern "C" __declspec(dllexport) UINT WINAPI PrepareDataRemoval(MSIHANDLE install)
{
  std::set<path> files;
  DataRemovalSelectionFailure selectionFailure = DataRemovalSelectionFailure::None;
  if (!selectedFiles(install, files, selectionFailure)) {
    return prepareError(install, selectionFailureReason(selectionFailure));
  }
  if (files.empty()) {
    return ERROR_SUCCESS;
  }
  if (!installerProperty(install, L"RollbackDisabled").empty() ||
      !installerProperty(install, L"DISABLEROLLBACK").empty()) {
    return prepareError(install, L"DATA_REMOVAL_PREPARE_REJECT:rollback-disabled");
  }
  GUID guid{};
  std::array<wchar_t, 39> id{};
  if (FAILED(CoCreateGuid(&guid)) || StringFromGUID2(guid, id.data(), static_cast<int>(id.size())) == 0) {
    return prepareError(install, L"DATA_REMOVAL_PREPARE_REJECT:guid");
  }
  std::wstring data = id.data();
  data.append(1, L'\n');
  for (const auto &file : files) {
    if (!plainFilePath(file)) {
      return prepareError(install, L"DATA_REMOVAL_PREPARE_REJECT:candidate-path");
    }
    data.append(file.native()).append(1, L'\n');
  }
  if (data.size() >= 32768) {
    return prepareError(install, L"DATA_REMOVAL_PREPARE_REJECT:payload-size");
  }
  for (auto *key : {L"RollbackDataRemoval", L"StageDataRemoval", L"CommitDataRemoval"}) {
    if (MsiSetPropertyW(install, key, data.c_str()) != ERROR_SUCCESS) {
      return prepareError(install, L"DATA_REMOVAL_PREPARE_REJECT:deferred-property");
    }
  }
  return ERROR_SUCCESS;
}

extern "C" __declspec(dllexport) UINT WINAPI RollbackDataRemoval(MSIHANDLE install)
{
  return runRemoval(install, RemovalPhase::Restore);
}

extern "C" __declspec(dllexport) UINT WINAPI StageDataRemoval(MSIHANDLE install)
{
  return runRemoval(install, RemovalPhase::Stage);
}

extern "C" __declspec(dllexport) UINT WINAPI CommitDataRemoval(MSIHANDLE install)
{
  return runRemoval(install, RemovalPhase::Commit);
}

//! Stage the install root for the deferred migration action.
/*!
Deferred actions run in the service process, where MsiGetTargetPathW is not
reliable. MSI passes a property with the same name as the action as
CustomActionData, so set that property here and let the deferred copy read it.
The same pattern as PrepareDataRemoval.
*/
extern "C" __declspec(dllexport) UINT WINAPI PrepareLegacyMigration(MSIHANDLE install)
{
  try {
    const auto root = transactionInstallRoot(install);
    if (!root) {
      // A plain new install still needs CustomActionData to satisfy the
      // deferred action; an empty value makes the migration a no-op.
      return MsiSetPropertyW(install, L"MigrateLegacyData", L"") == ERROR_SUCCESS
                 ? ERROR_SUCCESS
                 : reportInstallFailure(install, L"LEGACY_MIGRATION_PREPARE_REJECT:property");
    }
    return MsiSetPropertyW(install, L"MigrateLegacyData", root->c_str()) == ERROR_SUCCESS
               ? ERROR_SUCCESS
               : reportInstallFailure(install, L"LEGACY_MIGRATION_PREPARE_REJECT:property");
  } catch (...) {
    return reportInstallFailure(install, L"LEGACY_MIGRATION_PREPARE_REJECT:exception");
  }
}

//! Copy the legacy %ProgramData% configuration into the new install layout.
/*!
Runs deferred as SYSTEM after the new files are laid down, so the destination
ACL (Administrators/SYSTEM only) is writable. A plain new install has no legacy
directory, so this is a no-op; an in-place upgrade copies the user's settings
forward. Any failure aborts the transaction so the old install and its data
stay intact for a retry.
*/
extern "C" __declspec(dllexport) UINT WINAPI MigrateLegacyData(MSIHANDLE install)
{
  try {
    const auto value = installerProperty(install, L"CustomActionData");
    if (value.empty()) {
      return ERROR_SUCCESS; // No install root: not an installed-layout upgrade.
    }
    const path root(value);
    if (!plainFilePath(root)) {
      return reportInstallFailure(install, L"LEGACY_MIGRATION_REJECT:install-root");
    }
    const auto programData = knownFolder(FOLDERID_ProgramData);
    if (programData.empty()) {
      return reportInstallFailure(install, L"LEGACY_MIGRATION_REJECT:program-data");
    }
    if (!migrateLegacyDirectory(programData / kProductDirectory, root / L"user/shared")) {
      return reportInstallFailure(install, L"LEGACY_MIGRATION_REJECT:copy");
    }
    return ERROR_SUCCESS;
  } catch (...) {
    return reportInstallFailure(install, L"LEGACY_MIGRATION_REJECT:exception");
  }
}
