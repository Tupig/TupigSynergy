// SPDX-License-Identifier: MIT
#define SYNERGY_WINDOWS_UPGRADE_CODE L"{027D1C8A-E7A5-4754-BB93-B2D45BFDBDC8}"
#include "../../deploy/windows/SynergyInstallRoot.cpp"

int wmain(int argc, wchar_t **argv)
{
  if (argc != 2)
    return 2;
  const auto root = normalizedRoot(argv[1]);
  if (!root)
    return 3;
  std::fprintf(stderr, "registered-destination-safe=%d\n", safeDestination(*root, true));
  return 0;
}
