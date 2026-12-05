# SPDX-FileCopyrightText: (C) 2024 - 2025 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
# SPDX-License-Identifier: MIT

set(CORE_BINARY "${CMAKE_PROJECT_NAME}-core")
if(WIN32)
  string(APPEND CORE_BINARY ".exe")
endif()

configure_file(Constants.h.in Constants.h @ONLY)
configure_file(VersionInfo.h.in VersionInfo.h @ONLY)

add_library(common STATIC
  Coordinate.h
  Enums.h
  ExitCodes.h
  IpcToken.h
  IpcToken.cpp
  I18N.h
  I18N.cpp
  LogLevel.h
  NetworkInterfaces.cpp
  NetworkInterfaces.h
  NetworkProtocol.h
  PlatformInfo.h
  RuntimeContext.h
  RuntimeContext.cpp
  RuntimeLogPaths.cpp
  RuntimeLogPaths.h
  Settings.h
  Settings.cpp
  QSettingsProxy.cpp
  QSettingsProxy.h
  UrlConstants.h
  ${CMAKE_CURRENT_BINARY_DIR}/Constants.h
  ${CMAKE_CURRENT_BINARY_DIR}/VersionInfo.h
)

target_link_libraries(common PUBLIC Qt6::Core PRIVATE Qt6::Network)

if(WIN32)
  target_sources(common PRIVATE
    ../platform/win32/WindowsDataPaths.cpp
    ../platform/win32/WindowsDataPaths.h
    ../platform/win32/WindowsInstalledLogs.cpp
    ../platform/win32/WindowsInstalledLogs.h
  )
  target_link_libraries(common PUBLIC advapi32 wtsapi32)
endif()

if(APPLE)
  # SCDynamicStoreCopyComputerName: the machine name macOS shows everywhere else.
  target_link_libraries(common PUBLIC "-framework SystemConfiguration")
endif()

target_include_directories(common
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/lib>
    $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/src/lib>
)
