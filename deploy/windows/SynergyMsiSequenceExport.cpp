// SPDX-License-Identifier: MIT
#include <windows.h>

#include <msi.h>
#include <msiquery.h>

#include <cstdio>
#include <cwchar>

namespace {
bool absolutePath(const wchar_t *path)
{
  return std::wcslen(path) >= 3 && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
}

} // namespace

int wmain(int argc, wchar_t **argv)
{
  if (argc != 3 || !absolutePath(argv[1]) || !absolutePath(argv[2])) {
    return ERROR_INVALID_PARAMETER;
  }

  const DWORD attributes = GetFileAttributesW(argv[1]);
  if (attributes == INVALID_FILE_ATTRIBUTES ||
      (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) {
    return ERROR_FILE_NOT_FOUND;
  }
  const DWORD outputAttributes = GetFileAttributesW(argv[2]);
  if (outputAttributes == INVALID_FILE_ATTRIBUTES ||
      (outputAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != FILE_ATTRIBUTE_DIRECTORY) {
    return ERROR_PATH_NOT_FOUND;
  }

  MSIHANDLE database = 0;
  const UINT openStatus = MsiOpenDatabaseW(argv[1], MSIDBOPEN_READONLY, &database);
  if (openStatus != ERROR_SUCCESS) {
    std::fprintf(stderr, "MsiOpenDatabaseW failed: %u\n", openStatus);
    return static_cast<int>(openStatus);
  }

  const UINT exportStatus =
      MsiDatabaseExportW(database, L"InstallExecuteSequence", argv[2], L"InstallExecuteSequence.idt");
  MsiCloseHandle(database);
  if (exportStatus != ERROR_SUCCESS) {
    std::fprintf(stderr, "MsiDatabaseExportW failed: %u\n", exportStatus);
  }
  return static_cast<int>(exportStatus);
}
