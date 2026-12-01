// SPDX-License-Identifier: MIT
#include <cwchar>

#define SYNERGY_WINDOWS_UPGRADE_CODE L"{027D1C8A-E7A5-4754-BB93-B2D45BFDBDC8}"
#include "../../deploy/windows/SynergyInstallRoot.cpp"

int wmain(int argc, wchar_t **argv)
{
  if (argc != 4)
    return 2;
  const auto root = normalizedRoot(argv[1]);
  if (!root)
    return 3;
  const bool existing = std::wcscmp(argv[2], L"existing") == 0;
  const bool expected = std::wcscmp(argv[3], L"1") == 0;
  const bool actual = safeDestination(*root, existing);
  std::fprintf(stderr, "destination-safe=%d expected=%d\n", actual, expected);
  return actual == expected ? 0 : 1;
}
