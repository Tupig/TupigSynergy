# SPDX-FileCopyrightText: (C) 2024 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
# SPDX-License-Identifier: MIT

# HACK This is set when the files is included so its the real path
# calling CMAKE_CURRENT_LIST_DIR after include would return the wrong scope var
set(MY_DIR ${CMAKE_CURRENT_LIST_DIR})
set(OSX_BUNDLE ${BUILD_OSX_BUNDLE})

set(OS_STRING "macos-${BUILD_ARCHITECTURE}")

if (OSX_BUNDLE)
  # Resolve third-party runtime dependencies for both GUI and core. Qt's
  # deployment tool supplies dynamically loaded plugins; BundleUtilities then
  # closes the non-system dependency graph, also when Qt itself is static.
  set(MAC_DEPENDENCY_DIRS "")
  set(MAC_OPENSSL_ROOT "")
  get_property(mac_openssl_providers DIRECTORY "${PROJECT_SOURCE_DIR}/src/lib/net"
    PROPERTY SYNERGY_MAC_OPENSSL_PROVIDERS)
  if(NOT mac_openssl_providers)
    message(FATAL_ERROR "Missing validated OpenSSL provider identities for macOS packaging")
  endif()
  foreach(library IN LISTS mac_openssl_providers)
    if(IS_ABSOLUTE "${library}")
      get_filename_component(library_dir "${library}" DIRECTORY)
      list(APPEND MAC_DEPENDENCY_DIRS "${library_dir}")
      get_filename_component(real_library "${library}" REALPATH)
      get_filename_component(real_library_dir "${real_library}" DIRECTORY)
      get_filename_component(provider_root "${real_library_dir}" DIRECTORY)
      if(MAC_OPENSSL_ROOT AND NOT MAC_OPENSSL_ROOT STREQUAL provider_root)
        message(FATAL_ERROR "Selected OpenSSL SSL/Crypto providers have different roots; explicit notice provenance is required")
      endif()
      set(MAC_OPENSSL_ROOT "${provider_root}")
    endif()
  endforeach()
  list(REMOVE_DUPLICATES MAC_DEPENDENCY_DIRS)
  set(MAC_QT_ROOT "")
  foreach(property IN ITEMS IMPORTED_LOCATION_RELEASE IMPORTED_LOCATION_RELWITHDEBINFO IMPORTED_LOCATION)
    get_target_property(qt_location Qt${QT_VERSION_MAJOR}::Core ${property})
    if(qt_location AND qt_location MATCHES "^(.*)/lib/.*")
      set(MAC_QT_ROOT "${CMAKE_MATCH_1}")
      break()
    endif()
  endforeach()
  if(QT_IS_SHARED)
    find_program(DEPLOYQT NAMES macdeployqt HINTS "${MAC_QT_ROOT}/bin")
  endif()
  include("${PROJECT_SOURCE_DIR}/src/cmake/CiQtNotices.cmake")
  synergy_configure_ci_qt_notices("${MAC_QT_ROOT}" "${Qt${QT_VERSION_MAJOR}_VERSION}")
  # Qt's prebuilt Qt 6 OpenSSL plugin resolves ABI 3 with QLibrary, so this
  # dependency is invisible to otool/fixup_bundle when Qt is not openssl-linked.
  # A provider is used only while packaging; installed apps load their own copy.
  #
  # Only a Qt that actually ships the OpenSSL backend needs that runtime.
  # Qt built without OpenSSL links (the project's own macOS build) has no
  # backend plugin at all, and it uses the system TLS stack instead. Asking
  # for a runtime in that case is not merely wasteful: on a macOS 26 runner
  # Homebrew ships openssl@3 as a bottle built for that release, so its
  # deployment target is 26.0 and the provider check below would reject it
  # even though the packaged app never loads it.
  set(MAC_QT_SSL_ROOT "")
  set(qt_ssl_roots "${MAC_OPENSSL_ROOT}" "${MAC_QT_ROOT}")
  if(QT_IS_SHARED AND QT_VERSION_MAJOR EQUAL 6)
    # The plugin may sit in the tree's plugins/ directory or inside the
    # framework's own PlugIns directory, depending on the Qt layout.
    file(GLOB qt_openssl_backends
      "${MAC_QT_ROOT}/plugins/tls/libqopensslbackend.dylib"
      "${MAC_QT_ROOT}/lib/*/PlugIns/tls/libqopensslbackend.dylib")
    if(qt_openssl_backends)
      # Homebrew is an explicit CI-provider exception, never a local manifest
      # fallback. Local builds must obtain the matching runtime from their SDK.
      if("$ENV{GITHUB_ACTIONS}" STREQUAL "true")
        find_program(MAC_BREW_EXECUTABLE NAMES brew)
      endif()
      if("$ENV{GITHUB_ACTIONS}" STREQUAL "true" AND MAC_BREW_EXECUTABLE)
        execute_process(COMMAND "${MAC_BREW_EXECUTABLE}" --prefix openssl@3
          RESULT_VARIABLE brew_result OUTPUT_VARIABLE brew_ssl_root
          OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(brew_result EQUAL 0)
          list(APPEND qt_ssl_roots "${brew_ssl_root}")
        endif()
      endif()
      foreach(root IN LISTS qt_ssl_roots)
        if(EXISTS "${root}/lib/libssl.3.dylib" AND EXISTS "${root}/lib/libcrypto.3.dylib")
          get_filename_component(MAC_QT_SSL_ROOT "${root}" REALPATH)
          synergy_check_macos_provider("${MAC_QT_SSL_ROOT}/lib/libssl.3.dylib")
          synergy_check_macos_provider("${MAC_QT_SSL_ROOT}/lib/libcrypto.3.dylib")
          break()
        endif()
      endforeach()
    else()
      # Say so, so a missing provider is never mistaken for a silent skip.
      message(STATUS "The Qt tree has no OpenSSL TLS backend; no external OpenSSL runtime is needed.")
    endif()
  endif()
  set(MAC_VCPKG_SHARE "")
  if(VCPKG_INSTALLED_DIR AND VCPKG_TARGET_TRIPLET)
    set(MAC_VCPKG_SHARE "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share")
  endif()
  configure_file(
    ${CMAKE_SOURCE_DIR}/deploy/mac/deploy-bundle.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/mac-deploy-bundle.cmake
    @ONLY
  )
  install(SCRIPT ${CMAKE_CURRENT_BINARY_DIR}/mac-deploy-bundle.cmake)

  # Dependency fixups receive temporary ad-hoc signatures. Sign the completed
  # bundle only after every install() has populated its resources, immediately
  # before CPack builds the DMG. Use Developer ID when configured; otherwise
  # refresh the ad-hoc signature required by unsigned Apple Silicon snapshots.
  configure_file(
    ${CMAKE_SOURCE_DIR}/deploy/mac/codesign.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/mac-codesign.cmake
    @ONLY
  )
  set(CPACK_PRE_BUILD_SCRIPTS ${CMAKE_CURRENT_BINARY_DIR}/mac-codesign.cmake)
  # The pre-build signer generates a certificate-pinned Install.command beside
  # the app only when a real certificate identity is configured.
  set(CPACK_DMG_FORMAT "ULMO")

  set(CPACK_PACKAGE_ICON "${MY_DIR}/dmg-volume.icns")
  set(CPACK_DMG_BACKGROUND_IMAGE "${CMAKE_SOURCE_DIR}/deploy/mac/dmg-background.tiff")
  set(CPACK_DMG_DS_STORE_SETUP_SCRIPT "${MY_DIR}/generate_ds_store.applescript")
  set(CPACK_DMG_VOLUME_NAME "${CMAKE_PROJECT_PROPER_NAME}")
  set(CPACK_DMG_SLA_USE_RESOURCE_FILE_LICENSE OFF)
  set(CPACK_DMG_SLA_LANGUAGES "en_US;zh_CN")
  set(CPACK_DMG_SLA_DIR "${CMAKE_CURRENT_BINARY_DIR}/mac-dmg-sla")
  file(MAKE_DIRECTORY "${CPACK_DMG_SLA_DIR}")
  foreach(resource IN ITEMS license menu)
    configure_file("${MY_DIR}/sla/en_US.${resource}.txt"
      "${CPACK_DMG_SLA_DIR}/en_US.${resource}.txt" COPYONLY)
    set(chinese_resource "${MY_DIR}/sla/zh_CN.${resource}.txt")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${chinese_resource}")
    execute_process(
      COMMAND /usr/bin/iconv -f UTF-8 -t GB2312 "${chinese_resource}"
      OUTPUT_FILE "${CPACK_DMG_SLA_DIR}/zh_CN.${resource}.txt"
      COMMAND_ERROR_IS_FATAL ANY
    )
  endforeach()
  list(APPEND CPACK_POST_BUILD_SCRIPTS "${MY_DIR}/dmg-license.cmake")
  set(CPACK_GENERATOR "DragNDrop")
endif()
