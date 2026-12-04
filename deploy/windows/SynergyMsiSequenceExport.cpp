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

UINT exportTable(MSIHANDLE database, const wchar_t *table, const wchar_t *fileName, const wchar_t *output)
{
  const UINT status = MsiDatabaseExportW(database, table, output, fileName);
  if (status != ERROR_SUCCESS) {
    std::fwprintf(stderr, L"MsiDatabaseExportW %ls failed: %u\n", table, status);
  }
  return status;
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

  const UINT sequenceStatus = exportTable(database, L"InstallExecuteSequence", L"InstallExecuteSequence.idt", argv[2]);
  const UINT directoryStatus = exportTable(database, L"Directory", L"Directory.idt", argv[2]);
  const UINT propertyStatus = exportTable(database, L"Property", L"Property.idt", argv[2]);
  const UINT binaryStatus = exportTable(database, L"Binary", L"Binary.idt", argv[2]);
  const UINT actionStatus = exportTable(database, L"CustomAction", L"CustomAction.idt", argv[2]);
  MsiCloseHandle(database);
  if (sequenceStatus != ERROR_SUCCESS)
    return static_cast<int>(sequenceStatus);
  if (directoryStatus != ERROR_SUCCESS)
    return static_cast<int>(directoryStatus);
  if (propertyStatus != ERROR_SUCCESS)
    return static_cast<int>(propertyStatus);
  if (binaryStatus != ERROR_SUCCESS)
    return static_cast<int>(binaryStatus);
  if (actionStatus != ERROR_SUCCESS)
    return static_cast<int>(actionStatus);
  return 0;
}
