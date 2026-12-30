# SPDX-License-Identifier: MIT

add_executable(synergy-uninstall WIN32 WindowsUninstall.cpp)
add_library(synergy-install-actions SHARED WindowsInstallActions.cpp)
set_target_properties(synergy-uninstall PROPERTIES OUTPUT_NAME uninstall)
set_target_properties(synergy-install-actions PROPERTIES
  PREFIX ""
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/windows-install-tools/$<0:>")
target_compile_definitions(synergy-uninstall PRIVATE UNICODE _UNICODE)
target_compile_definitions(synergy-install-actions PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(synergy-uninstall PRIVATE msi shell32 user32)
target_link_libraries(synergy-install-actions PRIVATE msi advapi32 ole32 shell32 uuid)

# Both installer gates share their access control checks.
target_include_directories(synergy-install-actions PRIVATE ${CMAKE_SOURCE_DIR}/src/msi-acl)
target_link_libraries(synergy-install-actions PRIVATE synergy-msi-acl)

# The uninstaller lives in the install root, outside the app's DLL folder.
if(MSVC)
  set_target_properties(synergy-uninstall synergy-install-actions PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_compile_options(synergy-uninstall PRIVATE /utf-8)
  target_compile_options(synergy-install-actions PRIVATE /utf-8)
elseif(MINGW)
  target_link_options(synergy-uninstall PRIVATE -municode -static)
endif()

install(TARGETS synergy-uninstall RUNTIME DESTINATION .)
