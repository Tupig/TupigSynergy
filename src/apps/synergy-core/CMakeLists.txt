# SPDX-FileCopyrightText: (C) 2024 - 2025 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
# SPDX-FileCopyrightText: (C) 2012 - 2024 Symless Ltd
# SPDX-FileCopyrightText: (C) 2009 - 2012 Nick Bolton
# SPDX-License-Identifier: MIT

set(target ${CMAKE_PROJECT_NAME}-core)
set(filename synergy-core)

add_executable(${target}
  "${filename}.cpp"
  CoreArgs.h
  CoreArgParser.h
  CoreArgParser.cpp
)

if(WIN32)
  # Generate rc file
  set(EXE_DESCRIPTION "${CMAKE_PROJECT_PROPER_NAME} combined server and client application")
  set(EXE_ICON "IDI_SYNERGY ICON DISCARDABLE \"${CMAKE_SOURCE_DIR}/src/apps/res/branding/synergy.ico\"")
  configure_file(${CMAKE_SOURCE_DIR}/src/apps/res/windows.rc.in ${target}.rc)

  target_sources(${target} PRIVATE
    ${filename}.exe.manifest
    ${CMAKE_SOURCE_DIR}/src/apps/res/branding/synergy.ico
    ${CMAKE_CURRENT_BINARY_DIR}/${target}.rc
  )
endif()

target_link_libraries(
  ${target}
  arch
  base
  client
  io
  net
  platform
  server
  app
  Qt6::Widgets
  ${libs})

# Set output name with version
include(${CMAKE_SOURCE_DIR}/src/cmake/Synergy.cmake)
set_output_name(${target} SUFFIX "-core")

# Windows GUI packages carry these roles in synergy.exe. Keep this target
# available to developer tools and isolated startup tests.
if(NOT WIN32 OR NOT BUILD_GUI)
  install(
    TARGETS ${target}
    RUNTIME_DEPENDENCY_SET coreDeps
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  )
endif()

if(BUILD_OSX_BUNDLE)
  # Declare the helper as background-only before its QApplication starts.
  set(core_info_plist "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist")
  target_link_options(${target} PRIVATE "LINKER:SHELL:-sectcreate __TEXT __info_plist \"${core_info_plist}\"")
  set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${core_info_plist}")

  set_target_properties(${target} PROPERTIES
    BUILD_WITH_INSTALL_RPATH TRUE
    INSTALL_RPATH "@loader_path/../Libraries;@loader_path/../Frameworks"
    RUNTIME_OUTPUT_DIRECTORY $<TARGET_BUNDLE_CONTENT_DIR:${CMAKE_PROJECT_NAME}>/MacOS
  )
  if (APPLE_CODESIGN_DEV)
    configure_mac_codesign(${target})
  endif()
elseif(WIN32 AND NOT BUILD_GUI)
  install(RUNTIME_DEPENDENCY_SET coreDeps
    ${WIN32_RUNTIME_DEPENDENCY_SET_ARGS}
    PRE_EXCLUDE_REGEXES ${WIN32_PRE_EXCLUDE_REGEXES}
    POST_EXCLUDE_REGEXES ${WIN32_POST_EXCLUDE_REGEXES}
    RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR}
  )
elseif(NOT WIN32)
  generate_app_man(${target} "${CMAKE_PROJECT_DESCRIPTION}")
endif()
