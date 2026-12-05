# SPDX-FileCopyrightText: (C) 2025 Deskflow Developers
# SPDX-License-Identifier: MIT

if (WIN32)
  create_test(
    NAME WindowsInstalledLogsTests
    DEPENDS common
    SOURCE WindowsInstalledLogsTests.cpp
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
  )
  set_tests_properties(WindowsInstalledLogsTests PROPERTIES TIMEOUT 90)

  create_test(
    NAME MSWindowsClipboardTests
    DEPENDS platform
    LIBS base arch
    SOURCE MSWindowsClipboardTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )

  create_test(
    NAME MSWindowsClipboardConversionTests
    DEPENDS platform
    LIBS base arch
    SOURCE MSWindowsClipboardConversionTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )

  create_test(
    NAME Win32DropDataTests
    DEPENDS platform
    LIBS base arch
    SOURCE Win32DropDataTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
elseif(APPLE)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME MacUpdateInstallerTests
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/MacUpdateInstallerTests.py")
  set_tests_properties(MacUpdateInstallerTests PROPERTIES TIMEOUT 120)

  create_test(
    NAME OSXClipboardTests
    DEPENDS platform
    LIBS base arch
    SOURCE OSXClipboardTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
  create_test(
    NAME OSXPrivateClipboardTests
    DEPENDS platform
    LIBS base arch app
    SOURCE OSXPrivateClipboardTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
  set_tests_properties(OSXPrivateClipboardTests PROPERTIES TIMEOUT 15)
  create_test(
    NAME OSXClipboardConversionTests
    DEPENDS platform
    LIBS base arch app
    SOURCE OSXClipboardConversionTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
  create_test(
    NAME OSXEventQueueBufferTests
    DEPENDS platform
    LIBS base arch
    SOURCE OSXEventQueueBufferTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
  set_tests_properties(OSXEventQueueBufferTests PROPERTIES TIMEOUT 10)
  create_test(
    NAME OSXKeyStateTests
    DEPENDS platform
    LIBS base arch
    SOURCE OSXKeyStateTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
  create_test(
    NAME OSXScreenCoverageTests
    DEPENDS platform
    LIBS base arch app
    SOURCE OSXScreenCoverageTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
  set_tests_properties(OSXScreenCoverageTests PROPERTIES TIMEOUT 30)

  create_test(
    NAME OSXScreenInjectionCoverageTests
    DEPENDS platform
    LIBS base arch app
    SOURCE OSXScreenInjectionCoverageTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
  set_tests_properties(OSXScreenInjectionCoverageTests PROPERTIES TIMEOUT 30)

  create_test(
    NAME OSXInputSourceThreadTests
    DEPENDS platform
    SOURCE OSXInputSourceThreadTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
  set_tests_properties(OSXInputSourceThreadTests PROPERTIES TIMEOUT 15)
  create_test(
    NAME OSXKeyEventConversionTests
    DEPENDS platform
    LIBS base arch
    SOURCE OSXKeyEventConversionTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
  create_test(
    NAME OSXMediaKeySupportTests
    DEPENDS platform
    LIBS base arch
    SOURCE OSXMediaKeySupportTests.mm
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
  create_test(
    NAME OSXScreenInputTests
    DEPENDS platform
    LIBS base arch
    SOURCE OSXScreenInputTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
  create_test(
    NAME OSXKeyOutputFlagsTests
    DEPENDS platform
    LIBS base arch
    SOURCE OSXKeyOutputFlagsTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
  create_test(
    NAME OSXKeyResourceTests
    DEPENDS platform
    LIBS app
    SOURCE OSXKeyResourceTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
elseif(UNIX)
  if (BUILD_X11_SUPPORT)
    create_test(
      NAME XWindowsClipboardTests
      DEPENDS platform
      LIBS base arch
      SOURCE XWindowsClipboardTests.cpp
      WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
    )
  endif()
endif()

# Pure policy seams used by Win32 production code, runnable on every host.
foreach(policy Desks Hook Watchdog)
  create_test(
    NAME MSWindows${policy}Tests
    DEPENDS base
    LIBS arch
    SOURCE MSWindows${policy}Tests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
endforeach()

if(WIN32)
  create_test(
    NAME MSWindowsScreenSaverStateTests
    DEPENDS platform
    LIBS base arch
    SOURCE MSWindowsScreenSaverStateTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
  set_tests_properties(MSWindowsScreenSaverStateTests PROPERTIES TIMEOUT 20)

  create_test(
    NAME MSWindowsHookStateTests
    DEPENDS platform
    LIBS base arch
    SOURCE MSWindowsHookStateTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )

  # This is an explicit disposable-host helper for the historical v2.1.13
  # package probe.  It is intentionally not a CTest target.
  add_executable(WindowsV213DesktopDpiProbe EXCLUDE_FROM_ALL WindowsV213DesktopDpiProbe.cpp)
  set_target_properties(WindowsV213DesktopDpiProbe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
  target_compile_definitions(WindowsV213DesktopDpiProbe PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(WindowsV213DesktopDpiProbe PRIVATE Qt::Core Qt::Network iphlpapi user32 ws2_32 wtsapi32)

  # Invoked explicitly by a disposable packaged-core acceptance fixture.
  add_executable(WindowsCoreDpiProbe EXCLUDE_FROM_ALL WindowsCoreDpiProbe.cpp)
  set_target_properties(WindowsCoreDpiProbe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
  target_compile_definitions(WindowsCoreDpiProbe PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(WindowsCoreDpiProbe PRIVATE Qt::Core advapi32 iphlpapi user32 ws2_32)
  add_executable(WindowsCoreDpiDriver EXCLUDE_FROM_ALL WindowsCoreDpiDriver.cpp)
  set_target_properties(WindowsCoreDpiDriver PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
  target_compile_definitions(WindowsCoreDpiDriver PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(WindowsCoreDpiDriver PRIVATE gui Qt::Widgets Qt::Network)
  add_dependencies(WindowsCoreDpiDriver WindowsCoreDpiProbe)

  # Trial only. This target never joins default CTest, MSI payloads, or CI builds.
  add_executable(WindowsMsiOccupancyProbe EXCLUDE_FROM_ALL WindowsMsiOccupancyProbe.cpp)
  set_target_properties(WindowsMsiOccupancyProbe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
  target_include_directories(WindowsMsiOccupancyProbe PRIVATE "${CMAKE_SOURCE_DIR}/src/lib")
  target_compile_definitions(WindowsMsiOccupancyProbe PRIVATE NOMINMAX UNICODE _UNICODE)
  target_link_libraries(WindowsMsiOccupancyProbe PRIVATE Qt::Core msi rstrtmgr user32)

  # The disposable MSI verifier calls this executable explicitly after installation.
  add_executable(WindowsMsiAccessProbe WindowsMsiAccessProbe.cpp)
  set_target_properties(WindowsMsiAccessProbe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
  target_link_libraries(WindowsMsiAccessProbe PRIVATE advapi32 bcrypt netapi32)
  if(MINGW)
    target_link_options(WindowsMsiAccessProbe PRIVATE -municode)
  endif()

  create_test(
    NAME MSWindowsKeyStateTests
    DEPENDS platform
    LIBS base arch app
    SOURCE MSWindowsKeyStateTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
endif()

# Keep host-mutating tests visible and built, but require explicit execution opt-in.
if(NOT SYNERGY_ENABLE_INTERACTIVE_TESTS)
  foreach(_synergy_interactive_test IN ITEMS
    OSXKeyStateTests OSXClipboardTests OSXScreenInjectionCoverageTests
    MSWindowsClipboardTests MSWindowsScreenSaverStateTests XWindowsClipboardTests)
    if(TEST ${_synergy_interactive_test})
      set_tests_properties(${_synergy_interactive_test} PROPERTIES DISABLED TRUE)
    endif()
  endforeach()
endif()
