# SPDX-FileCopyrightText: (C) 2012 - 2026 TuPig
# SPDX-License-Identifier: MIT

# The root CMakeLists includes this file once, right after project(); the three
# app CMakeLists include it again only to reach set_output_name() historically.
# A GLOBAL guard makes those repeats free no-ops: every variable set here lands
# in the top-level directory scope (so all subdirectories inherit it) and the
# options/cache entries were global to begin with.
include_guard(GLOBAL)

# Must be included after the project() call and the CMAKE_PROJECT_*
# defaults are set, so these overrides take effect.
set(CMAKE_PROJECT_PROPER_NAME "TuPig Synergy")
set(CMAKE_PROJECT_VENDOR "TuPig")
set(CMAKE_PROJECT_COPYRIGHT "(C) 2012-2026 ${CMAKE_PROJECT_VENDOR}")
set(CMAKE_PROJECT_CONTACT "https://github.com/Tupig/Tupig_synergy/issues")
set(CMAKE_PROJECT_REV_FQDN "com.tupig.synergy")
set(CMAKE_PROJECT_DOMAIN "tupig.com")
set(CMAKE_PROJECT_HOMEPAGE_URL "https://tupig.com")

# Display brand. Window title / About use SYNERGY_DISPLAY_NAME.
# Default matches CMAKE_PROJECT_PROPER_NAME ("TuPig Synergy") so the UI and
# Linux desktop entry agree (U-17 (#100)). Core flavor keeps a distinct headless label.
# Paths stay on CMAKE_PROJECT_PROPER_NAME (U-09 (#92) by design: dirs with spaces,
# file names use kAppId "synergy").
option(SYNERGY_CORE_FLAVOR "Build as TuPig Synergy Core" OFF)
if(SYNERGY_CORE_FLAVOR)
  set(SYNERGY_DISPLAY_NAME "TuPig Synergy Core")
else()
  set(SYNERGY_DISPLAY_NAME "TuPig Synergy")
endif()
add_compile_definitions(SYNERGY_DISPLAY_NAME="${SYNERGY_DISPLAY_NAME}")

# Core 版本预置无界面构建的默认值（不编译 GUI、不编译安装包）。
# 缓存写入不加 FORCE：预置只填空槽位，同时传 -DBUILD_GUI=ON 时仍以用户为准。
if(SYNERGY_CORE_FLAVOR)
  set(BUILD_GUI OFF CACHE BOOL "Build GUI")
  set(BUILD_INSTALLER OFF CACHE BOOL "Build installer")
  # macOS 上 core 通常嵌进 GUI 的 .app 包里
  # （$<TARGET_BUNDLE_CONTENT_DIR:Synergy>），但 BUILD_GUI=OFF 时那个目标不存在，
  # cmake 生成会失败。无界面构建直接交付 core 二进制，所以 bundle 也一起关掉。
  set(BUILD_OSX_BUNDLE OFF CACHE BOOL "Build mac os bundle")
endif()

# Resource paths consumed by src/lib/app/gui/CMakeLists.txt.
set(GUI_RES_DIR "${CMAKE_SOURCE_DIR}/src/apps/res/branding")
set(GUI_QRC_FILE "${GUI_RES_DIR}/synergy.qrc")

# Project name. project() above already sets it; repeated here so this file
# stays correct regardless of include order. The name cascades into binary names
# (${CMAKE_PROJECT_NAME}-core, etc.), install paths, package names,
# translation file naming, and CPack metadata. Source files in src/apps/*/
# are patched to use literal filenames since they previously assumed
# target name == source basename.
set(CMAKE_PROJECT_NAME synergy)

# Synergy version. Base semver and composition rules — dev/snapshot/release
# suffix, rev count — live in cmake/Version.cmake via synergy_compute_version()
# so the CI-side version (package filenames, S3 paths, etc.) matches what the
# binaries report. Default mode is dev; flip with -DSYNERGY_VERSION_RELEASE=ON or
# -DSYNERGY_VERSION_SNAPSHOT=ON for CI/release builds.
option(SYNERGY_VERSION_RELEASE "Release version" OFF)
option(SYNERGY_VERSION_SNAPSHOT "Snapshot version" OFF)

include(${CMAKE_CURRENT_LIST_DIR}/Version.cmake)
synergy_compute_version("${CMAKE_SOURCE_DIR}"
  CMAKE_PROJECT_VERSION
  CMAKE_PROJECT_VERSION_TWEAK
  CMAKE_PROJECT_VERSION_BASE
)
set(CMAKE_PROJECT_VERSION_MAJOR ${SYNERGY_VERSION_MAJOR})
set(CMAKE_PROJECT_VERSION_MINOR ${SYNERGY_VERSION_MINOR})
set(CMAKE_PROJECT_VERSION_PATCH ${SYNERGY_VERSION_PATCH})

# Human-facing version. The composed version already carries its build metadata
# (dev: +<sha>, snapshot: +rN), so it is the display string as-is. Snapshot is the
# exception: +rN is a rev count, not the commit, so append the short sha for
# traceability. Dev already embeds the sha (don't double it); release stays clean.
# Consumed by VersionInfo.h.in (kDisplayVersion).
if(SYNERGY_VERSION_SNAPSHOT AND GIT_SHA_SHORT)
  set(CMAKE_PROJECT_VERSION_DISPLAY "${CMAKE_PROJECT_VERSION} (${GIT_SHA_SHORT})")
else()
  set(CMAKE_PROJECT_VERSION_DISPLAY "${CMAKE_PROJECT_VERSION}")
endif()

if(NOT SYNERGY_VERSION_RELEASE AND NOT SYNERGY_VERSION_SNAPSHOT)
  add_compile_definitions(SYNERGY_VERSION_DEV)
endif()

# Compile activation in for distributable builds only; dev builds opt in at
# runtime via Synergy.test.conf (licensing=true) so local iteration isn't gated
# on a serial key.
if(SYNERGY_VERSION_RELEASE OR SYNERGY_VERSION_SNAPSHOT)
  add_compile_definitions(SYNERGY_ENABLE_ACTIVATION)
endif()

# Function to set the output name of an executable.
# Usage: set_output_name(<target> [SUFFIX <suffix>])
# Example: set_output_name(synergy-core SUFFIX "-core")   -> synergy-core(.exe)
#
# CMake target suffixes remain useful for non-Windows helpers. A Windows GUI
# build packages one stable synergy.exe for GUI, core and service roles.
function(set_output_name TARGET)
  cmake_parse_arguments(ARG "" "SUFFIX" "" ${ARGN})

  set(_output_name "${CMAKE_PROJECT_NAME}${ARG_SUFFIX}")

  set_target_properties(${TARGET} PROPERTIES
    OUTPUT_NAME ${_output_name}
  )

  message(STATUS "Set output name for ${TARGET}: ${_output_name}")
endfunction()

# Retained package metadata version. The Windows image name is always
# synergy.exe; do not derive a filename from this value.
set(SYNERGY_GUI_VERSION "${SYNERGY_VERSION_MAJOR}.${SYNERGY_VERSION_MINOR}.${SYNERGY_VERSION_PATCH}")
if(SYNERGY_VERSION_STAGE)
  string(APPEND SYNERGY_GUI_VERSION "-${SYNERGY_VERSION_STAGE}")
endif()
set(SYNERGY_GUI_EXE_NAME "synergy_${SYNERGY_GUI_VERSION}")
