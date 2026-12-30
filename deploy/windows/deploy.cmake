# SPDX-FileCopyrightText: (C) 2024 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
# SPDX-License-Identifier: MIT

# HACK This is set when the files is included so its the real path
# calling CMAKE_CURRENT_LIST_DIR after include would return the wrong scope var
set(MY_DIR ${CMAKE_CURRENT_LIST_DIR})

# App-local official VC redistributable files give MSI and portable archives the
# same dependency closure. Every flavor, including development, must be usable.
set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION "${CMAKE_INSTALL_BINDIR}")
set(_crt_dlls "")
if(CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "DLL")
  include(InstallRequiredSystemLibraries)
  set(_crt_dlls "${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS}")
  if(NOT _crt_dlls)
    string(TOLOWER "${BUILD_ARCHITECTURE}" _crt_arch)
    if(_crt_arch MATCHES "^(x86_64|amd64)$")
      set(_crt_arch x64)
    elseif(_crt_arch STREQUAL "aarch64")
      set(_crt_arch arm64)
    endif()
    set(_crt_dirs "")
    foreach(_redist_root IN ITEMS "$ENV{VCToolsRedistDir}" "$ENV{VCINSTALLDIR}/Redist/MSVC")
      if(_redist_root AND IS_DIRECTORY "${_redist_root}")
        file(GLOB_RECURSE _redist_files "${_redist_root}/*.dll")
        foreach(_file IN LISTS _redist_files)
          string(TOLOWER "${_file}" _lower)
          if(_lower MATCHES "/${_crt_arch}/microsoft\\.vc[0-9]+\\.crt/[^/]+\\.dll$" AND
              NOT _lower MATCHES "(debug|spectre|onecore)")
            get_filename_component(_directory "${_file}" DIRECTORY)
            list(APPEND _crt_dirs "${_directory}")
          endif()
        endforeach()
      endif()
    endforeach()
    if(_crt_dirs)
      list(REMOVE_DUPLICATES _crt_dirs)
      list(SORT _crt_dirs COMPARE NATURAL ORDER DESCENDING)
      list(GET _crt_dirs 0 _crt_directory)
      file(GLOB _crt_dlls "${_crt_directory}/*.dll")
    endif()
  endif()
  if(NOT _crt_dlls)
    message(FATAL_ERROR "Dynamic CRT packaging requires official VC redistributable DLLs for this architecture")
  endif()
  # Discover official sources here; pre-cpack copies only imported CRT dependencies.
else()
  message(STATUS "Static CRT: no VC redistributable payload is needed")
endif()

# Paths used only at packaging time. They never enter installed configuration.
set(WINDOWS_PACKAGE_SEARCH_DIRS "${OPENSSL_EXE_DIR};${OPENSSL_ROOT_DIR}/bin")
foreach(_crt_dll IN LISTS _crt_dlls)
  get_filename_component(_crt_dir "${_crt_dll}" DIRECTORY)
  list(APPEND WINDOWS_PACKAGE_SEARCH_DIRS "${_crt_dir}")
endforeach()
set(WINDOWS_QT_PREFIX "")
foreach(_location_property IN ITEMS IMPORTED_LOCATION_RELEASE IMPORTED_LOCATION_RELWITHDEBINFO IMPORTED_LOCATION)
  get_target_property(_qt_core Qt${QT_VERSION_MAJOR}::Core "${_location_property}")
  if(_qt_core AND EXISTS "${_qt_core}")
    get_filename_component(_qt_bin "${_qt_core}" DIRECTORY)
    get_filename_component(WINDOWS_QT_PREFIX "${_qt_bin}/.." ABSOLUTE)
    list(APPEND WINDOWS_PACKAGE_SEARCH_DIRS "${_qt_bin}")
    break()
  endif()
endforeach()
if(QT_IS_SHARED)
  find_program(DEPLOYQT NAMES windeployqt HINTS "${WINDOWS_QT_PREFIX}/bin")
endif()
include("${PROJECT_SOURCE_DIR}/src/cmake/CiQtNotices.cmake")
synergy_configure_ci_qt_notices("${WINDOWS_QT_PREFIX}" "${Qt${QT_VERSION_MAJOR}_VERSION}")
# The copyright files of the dependencies the installer ships. They live in
# the repository so that the packaging step does not depend on an installed
# package tree. The vcpkg installed tree is used when it holds the same
# material, which is the case for a local build that installed the ports.
set(WINDOWS_VCPKG_LICENSES "${PROJECT_SOURCE_DIR}/third_party/licenses/vcpkg")
set(WINDOWS_VCPKG_SHARE "")
if(VCPKG_INSTALLED_DIR AND VCPKG_TARGET_TRIPLET)
  set(WINDOWS_VCPKG_SHARE "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share")
endif()
configure_file(${MY_DIR}/pre-cpack.cmake.in ${CMAKE_CURRENT_BINARY_DIR}/pre-cpack.cmake @ONLY)
set(CPACK_PRE_BUILD_SCRIPTS ${CMAKE_CURRENT_BINARY_DIR}/pre-cpack.cmake)
configure_file(${MY_DIR}/cpack-options.cmake.in ${CMAKE_CURRENT_BINARY_DIR}/cpack-options.cmake @ONLY)
set(CPACK_PROJECT_CONFIG_FILE ${CMAKE_CURRENT_BINARY_DIR}/cpack-options.cmake)

set(OS_STRING "win-${BUILD_ARCHITECTURE}")

list(APPEND CPACK_GENERATOR "7Z")

# If WiX 4+ is installed make a package. CPack drives the WiX v4 toolchain
# schema; the WiX 5.0.2 in the repository still accepts v4 documents. Keep
# this in step with .github/actions/install-dependencies/action.yml (A-23
# (#47)), which puts that toolset on PATH.
find_program(WIX_APP wix)
if(WIX_APP)
  set(CPACK_WIX_VERSION 4)
  set(CPACK_WIX_ARCHITECTURE ${BUILD_ARCHITECTURE})
  list(APPEND CPACK_GENERATOR "WIX")

  # This action runs before the app-local runtime is installed. The packaging
  # helper has no third-party dependencies and does not change the app CRT.
  add_library(SynergyInstallRoot MODULE "${MY_DIR}/SynergyInstallRoot.cpp")
  set_target_properties(SynergyInstallRoot PROPERTIES
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<0:>"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<0:>"
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_compile_definitions(SynergyInstallRoot PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE
    "SYNERGY_WINDOWS_UPGRADE_CODE=L\"{${SYNERGY_WINDOWS_UPGRADE_GUID}}\"")
  target_include_directories(SynergyInstallRoot PRIVATE "${CMAKE_SOURCE_DIR}/src/msi-acl")
  target_link_libraries(SynergyInstallRoot PRIVATE msi advapi32 synergy-msi-acl)

  add_executable(SynergyMsiSequenceExport "${MY_DIR}/SynergyMsiSequenceExport.cpp")
  set_target_properties(SynergyMsiSequenceExport PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<0:>"
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_compile_definitions(SynergyMsiSequenceExport PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
  target_link_libraries(SynergyMsiSequenceExport PRIVATE msi)
endif()

set(CPACK_PACKAGE_NAME "${CMAKE_PROJECT_PROPER_NAME}")

# Menu Entry. Point the Start Menu shortcut at the stable launcher copy so
# Windows keeps the tray icon visible across versioned updates.
set(CPACK_WIX_PROGRAM_MENU_FOLDER "${CMAKE_PROJECT_PROPER_NAME}")
set(CPACK_PACKAGE_EXECUTABLES "synergy" "${CMAKE_PROJECT_PROPER_NAME}")

# Default Install Path
set(CPACK_PACKAGE_INSTALL_DIRECTORY "${CMAKE_PROJECT_PROPER_NAME}")

# A nonempty ARP option disables CPack's implicit INSTALL_ROOT AppSearch.
# The WiX patch publishes the final costed root in both installer sequences.
set(CPACK_WIX_PROPERTY_ARPINSTALLLOCATION "PendingCosting")
set(SYNERGY_INSTALL_ROOT_HELPER "${CMAKE_CURRENT_BINARY_DIR}/SynergyInstallRoot.dll")
set(SYNERGY_INSTALL_ACTIONS_HELPER "${CMAKE_BINARY_DIR}/windows-install-tools/synergy-install-actions.dll")

# Wix Specific Values
set(CPACK_WIX_UPGRADE_GUID "${SYNERGY_WINDOWS_UPGRADE_GUID}")
# Chinese-first product: the WiX 5.0.2 UI extension ships WixUI_zh-CN.wxl,
# but the Firewall and Util extensions do not ship a zh-CN catalogue. Supply
# their strings from WixExtensions.zh-CN.wxl via -loc; the Windows job uploads
# wix.log if this still fails.
#
# CPack splits this option on semicolons and emits one `-culture` per entry
# (Source/CPack/WiX/cmCPackWIXGenerator.cxx), so the MSI carries both
# localizations and Windows picks the one matching the user's UI language.
# zh-CN stays first: it is also the fallback for languages we do not ship, and
# the product is Chinese-first.
set(CPACK_WIX_CULTURES "zh-CN;en-US")
# CPack quotes each extra flag itself, so pass -loc and the path unquoted.
set(CPACK_WIX_BUILD_EXTRA_FLAGS
  "-loc;${CMAKE_SOURCE_DIR}/deploy/windows/WixExtensions.zh-CN.wxl;-loc;${CMAKE_SOURCE_DIR}/deploy/windows/Product.en-US.wxl")
list(APPEND CPACK_WIX_BUILD_EXTRA_FLAGS "-dcl" "high")
set(CPACK_WIX_UI_BANNER "${CMAKE_SOURCE_DIR}/deploy/windows/wix-banner.png")
set(CPACK_WIX_UI_DIALOG "${CMAKE_SOURCE_DIR}/deploy/windows/wix-dialog.png")

# Required Extra Extenstions
list(APPEND CPACK_WIX_EXTENSIONS "WixToolset.Util.wixext" "WixToolset.Firewall.wixext")

# Make sure to also put the xmlns for the ext into the wix block on generated files
list(APPEND CPACK_WIX_CUSTOM_XMLNS "util=http://wixtoolset.org/schemas/v4/wxs/util" "firewall=http://wixtoolset.org/schemas/v4/wxs/firewall")

# Protect the directories that contain executable code before InstallFiles.
# The CPack directory IDs correspond to bin and the shared Qt staging tree.
set(_wix_program_permissions "O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;BU)")
set(_wix_plugin_component "")
if(QT_IS_SHARED)
  string(CONFIGURE [=[
      <Component Id="SynergyPluginsPermissions" Directory="CM_DP_plugins" Guid="96F462C2-AEAE-4C0F-B9E8-011A55E07904" KeyPath="yes">
        <CreateFolder><PermissionEx Sddl="@_wix_program_permissions@" /></CreateFolder>
      </Component>
]=] _wix_plugin_component @ONLY)
endif()
configure_file(
  "${MY_DIR}/wix-runtime-directories.wxs.in"
  "${CMAKE_CURRENT_BINARY_DIR}/wix-runtime-directories.wxs" @ONLY
)

# Preserve MSI service and firewall registration.
configure_file(
  ${MY_DIR}/wix-patch.xml.in
  ${CMAKE_CURRENT_BINARY_DIR}/wix-patch.xml @ONLY
)

# This patch sets up firewall rules and the service.
set(CPACK_WIX_PATCH_FILE "${CMAKE_CURRENT_BINARY_DIR}/wix-patch.xml")
set(CPACK_WIX_EXTRA_SOURCES
  "${MY_DIR}/wix-log-directories.wxs"
  "${CMAKE_CURRENT_BINARY_DIR}/wix-runtime-directories.wxs"
)
