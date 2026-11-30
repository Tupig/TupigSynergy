// SPDX-License-Identifier: MIT
#include <windows.h>

#include <cstdio>
#include <cstring>

int main(int argc, char **argv)
{
  if (argc != 2)
    return 2;

  const auto context = GetThreadDpiAwarenessContext();
  const bool v1 = AreDpiAwarenessContextsEqual(context, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
  const bool v2 = AreDpiAwarenessContextsEqual(context, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  const bool expectedV2 = std::strcmp(argv[1], "v2") == 0;
  std::printf("manifest DPI context v1=%d v2=%d expected=%s\n", v1, v2, argv[1]);
  if (expectedV2)
    return v2 && !v1 ? 0 : 1;
  if (!v1 || v2)
    return 1;

  // Match the transition attempted by Qt when the manifest selects its older mode.
  if (SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
    std::fprintf(stderr, "Process DPI awareness unexpectedly changed\n");
    return 1;
  }
  const DWORD error = GetLastError();
  std::printf("Attempt to select v2 after manifest startup failed with %lu\n", error);
  return error == ERROR_ACCESS_DENIED ? 0 : 1;
}
