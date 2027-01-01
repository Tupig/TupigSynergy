# SPDX-FileCopyrightText: Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
# SPDX-License-Identifier: MIT
set_directory_properties(PROPERTIES CLEAN_NO_CUSTOM 1)
option(CLEAN_TRS "Clean obsolete translations from tr files" OFF)
find_package(Qt6 ${REQUIRED_QT_VERSION} REQUIRED NO_MODULE COMPONENTS LinguistTools)

# Keep in lockstep with kUpstreamId / I18N filters. Value is the CMake project
# name captured in the root CMakeLists.txt as UPSTREAM_PROJECT_NAME before
# Synergy.cmake overrides CMAKE_PROJECT_NAME - currently "synergy". Renaming
# .ts files without updating those two sites silently disables translations.
set(filename "${UPSTREAM_PROJECT_NAME}")

# The languages the product ships. I18N only offers English and Simplified
# Chinese (see kLanguages in src/lib/common/I18N.cpp), so the other catalogues
# are not built and not deployed: they only made the packages larger.
#
# To add a language, add the 639 shortname here, add it to kLanguages in
# src/lib/common/I18N.cpp, add it to CFBundleLocalizations in
# src/apps/res/synergy.plist.in, and pass it to windeployqt in
# deploy/windows/pre-cpack.cmake.in.
set (translations
  ${filename}_zh_CN.ts
)

# macOS resolves the application locale from the localizations the bundle
# declares. A bundle that omits CFBundleLocalizations starts in the development
# region (English) even when the system language is Chinese, so keep the plist
# in step with the catalogues above. zh_CN is matched through the script-based
# zh-Hans/zh-Hant identifiers macOS reports.
file(READ "${CMAKE_SOURCE_DIR}/src/apps/res/synergy.plist.in" _bundle_plist)
set(_bundle_languages en)
foreach(_ts IN LISTS translations)
  string(REPLACE "${filename}_" "" _lang "${_ts}")
  string(REPLACE ".ts" "" _lang "${_lang}")
  if(_lang STREQUAL "zh_CN")
    list(APPEND _bundle_languages zh-Hans zh-Hant)
  else()
    list(APPEND _bundle_languages "${_lang}")
  endif()
endforeach()
foreach(_bundle_language IN LISTS _bundle_languages)
  if(NOT _bundle_plist MATCHES "<string>${_bundle_language}</string>")
    message(FATAL_ERROR
      "CFBundleLocalizations is missing '${_bundle_language}' in "
      "src/apps/res/synergy.plist.in; macOS would fall back to English.")
  endif()
endforeach()

# Trees scanned for translatable strings.
#
# The Synergy overlay under src/lib/app carries user-visible strings of its own
# (the settings scope tab, the About dialog). lupdate only looks where it is
# told, so omitting it left those strings English in every language while the
# .ts files still reported themselves complete - an easy thing to miss.
# src/ already covers src/lib/app recursively.
set(TR_SOURCE_DIRS
  ${CMAKE_SOURCE_DIR}/src
)

set(TR_OPTIONS -no-ui-lines -locations none -silent)
if(CLEAN_TRS)
  list(APPEND TR_OPTIONS -no-obsolete)
endif()

# Normal builds compile the reviewed catalogues without changing source TS files.
# Updating messages is a separate, explicit maintenance operation, never an ALL dependency.
qt_add_translation(TRS ${filename}_en.ts ${filename}_zh_CN.ts)
set(_maintenance_ts ${translations})
list(TRANSFORM _maintenance_ts PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
add_custom_target(update_translations
  COMMAND Qt6::lupdate ${TR_OPTIONS} -pluralonly ${TR_SOURCE_DIRS}
    -ts "${CMAKE_CURRENT_SOURCE_DIR}/${filename}_en.ts"
  COMMAND Qt6::lupdate ${TR_OPTIONS} ${TR_SOURCE_DIRS} -ts ${_maintenance_ts}
  COMMENT "Explicitly updating translation source catalogues"
  VERBATIM
)

# Qt ships its own strings (standard dialog buttons such as Save/Cancel, built-in
# widget and file-dialog text) as qtbase_<lang>.qm, separately from the
# application's catalogues; I18N loads them as qt_<lang>.qm. Nothing on Windows or
# Linux copied them, so Qt's UI stayed English there even when the application was
# translated.
#
# Locate them first. Two layouts occur: vcpkg installs them under
# <installed>/<triplet>/translations/Qt6, while a stock Qt keeps them relative to
# the tools (derived here from lupdate's own location). They are then copied into
# the build directory under the names I18N expects, so they travel with the
# application catalogues.
get_target_property(lupdate_executable Qt6::lupdate IMPORTED_LOCATION)
get_filename_component(_qt_bin_dir "${lupdate_executable}" DIRECTORY)
file(REAL_PATH "${_qt_bin_dir}/../" QT_ROOT_DIR)

# System Qt (distro packages) puts catalogues under /usr/share/qt6/translations,
# which is neither under QT_ROOT_DIR (derived from lupdate's bin/) nor covered by
# the old suffixes - configure failed on every Linux CI leg with
# "Could not find qtbase_en.qm". Search /usr and /usr/local explicitly as well.
find_file(
  _QT_QM_FILE
  NAMES qtbase_en.qm
  PATHS
    "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}"
    "${QT_ROOT_DIR}"
    "/usr"
    "/usr/local"
  PATH_SUFFIXES
    "translations/Qt6"
    "translations"
    "share/qt/translations"
    "share/qt6/translations"
  REQUIRED
)
get_filename_component(QT_LANG_PATH "${_QT_QM_FILE}" DIRECTORY)

set(QT_TRANSLATION_FILES)
set(_qt_langs ${filename}_en.ts ${filename}_zh_CN.ts)
foreach(_ts IN LISTS _qt_langs)
  string(REPLACE "${filename}_" "" _lang "${_ts}")
  string(REPLACE ".ts" "" _lang "${_lang}")
  set(_qt_qm "${CMAKE_CURRENT_BINARY_DIR}/qt_${_lang}.qm")
  set(_qt_qm_src "${QT_LANG_PATH}/qtbase_${_lang}.qm")
  # Not every distro package ships every language (Fedora's qt6-qttranslations
  # provides qtbase_en.qm but not qtbase_es.qm, which made the hard DEPENDS fail
  # at build time with "missing and no known rule to make it"). Skip languages
  # the system Qt does not provide; the app's own .ts catalogues still build.
  if(EXISTS "${_qt_qm_src}")
    add_custom_command(
      OUTPUT "${_qt_qm}"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_qt_qm_src}" "${_qt_qm}"
      DEPENDS "${_qt_qm_src}"
      COMMENT "Copying Qt translations for ${_lang}"
      VERBATIM
    )
    list(APPEND QT_TRANSLATION_FILES "${_qt_qm}")
  else()
    message(STATUS "Qt catalogue qtbase_${_lang}.qm not found under ${QT_LANG_PATH}; skipping")
  endif()
endforeach()

# Expose everything the runtime needs to the parent scope so the top-level build
# can deploy it next to the executables. Without this the binaries look for
# <appDir>/translations, find nothing in a plain build tree, and fall back to
# English even on a non-English system.
set(SYNERGY_TRANSLATION_FILES ${TRS} ${QT_TRANSLATION_FILES} PARENT_SCOPE)

#ensure that the targets are built always
add_custom_target(app_translations ALL DEPENDS ${TRS} ${QT_TRANSLATION_FILES})

if (NOT BUILD_OSX_BUNDLE)
  # install our translations
  install(FILES ${TRS} ${QT_TRANSLATION_FILES} DESTINATION ${CMAKE_INSTALL_I18N_DIR})
endif()
