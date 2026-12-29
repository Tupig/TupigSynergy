if(EXISTS "${CURRENT_INSTALLED_DIR}/share/libressl/copyright"
    OR EXISTS "${CURRENT_INSTALLED_DIR}/share/boringssl/copyright")
    message(FATAL_ERROR "Can't build openssl if libressl/boringssl is installed. Please remove libressl/boringssl, and try install openssl again if you need it.")
endif()

if(VCPKG_TARGET_IS_EMSCRIPTEN)
    vcpkg_check_linkage(ONLY_STATIC_LIBRARY)
endif()

# The upstream port downloads the archive from GitHub, and GitHub's two
# packaging routes produce different bytes for the same commit: the
# codeload archive and the API tarball do not match each other, so a machine
# that has one cannot satisfy the other's checksum. Two machines then fail
# the same build for different reasons.
#
# The archive therefore ships with the repository. Its checksum is recorded
# in third_party/lock.json and checked here, so the bytes that get built are
# the bytes that were reviewed.
set(SOURCES_DIR "${VCPKG_ROOT_DIR}/../sources/openssl")
set(OPENSSL_ARCHIVE "${SOURCES_DIR}/openssl-openssl-openssl-${VERSION}.tar.gz")
set(OPENSSL_SHA512 "03367f48b57ab42a6d14ce39707a69b41fcd015487449b5ffeb6c9cd33081e25ac86112acc1bfeb47362805ad58ba79a5f5c8098f24902f87c25346cc2a52c86")
if(NOT EXISTS "${OPENSSL_ARCHIVE}")
    message(FATAL_ERROR
        "The OpenSSL source archive is missing: ${OPENSSL_ARCHIVE}\n"
        "It ships with the repository under third_party/sources/openssl. "
        "See third_party/MANIFEST.md for its origin and checksum.")
endif()
file(SHA512 "${OPENSSL_ARCHIVE}" OPENSSL_ARCHIVE_SHA512)
if(NOT OPENSSL_ARCHIVE_SHA512 STREQUAL OPENSSL_SHA512)
    message(FATAL_ERROR
        "The OpenSSL source archive does not match its recorded checksum.\n"
        "  file:     ${OPENSSL_ARCHIVE}\n"
        "  expected: ${OPENSSL_SHA512}\n"
        "  actual:   ${OPENSSL_ARCHIVE_SHA512}")
endif()

vcpkg_extract_source_archive_ex(
    OUT_SOURCE_PATH SOURCE_PATH
    ARCHIVE "${OPENSSL_ARCHIVE}"
    REF "openssl-${VERSION}"
    PATCHES
        cmake-config.patch
        command-line-length.patch
        script-prefix.patch
        windows/install-layout.patch
        windows/install-pdbs.patch
        windows/install-programs.diff # https://github.com/openssl/openssl/issues/28744
        unix/android-cc.patch
        unix/move-openssldir.patch
        unix/no-empty-dirs.patch
        unix/no-static-libs-for-shared.patch
)
z_vcpkg_add_spdx_resource(
    NAME "openssl"
    DOWNLOAD_LOCATION "git+https://github.com/openssl/openssl@openssl-${VERSION}"
    SHA512 "${OPENSSL_SHA512}"
)

vcpkg_list(SET CONFIGURE_OPTIONS
    enable-static-engine
    enable-capieng
    no-tests
    no-docs
)

# https://github.com/openssl/openssl/blob/master/INSTALL.md#enable-ec_nistp_64_gcc_128
vcpkg_cmake_get_vars(cmake_vars_file)
include("${cmake_vars_file}")
if(VCPKG_DETECTED_CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$"
   AND VCPKG_TARGET_ARCHITECTURE MATCHES "^(x64|arm64|riscv64|ppc64le)$")
    vcpkg_list(APPEND CONFIGURE_OPTIONS enable-ec_nistp_64_gcc_128)
endif()

set(INSTALL_FIPS "")
if("fips" IN_LIST FEATURES)
    vcpkg_list(APPEND INSTALL_FIPS install_fips)
    vcpkg_list(APPEND CONFIGURE_OPTIONS enable-fips)
endif()

if(VCPKG_LIBRARY_LINKAGE STREQUAL "dynamic")
    vcpkg_list(APPEND CONFIGURE_OPTIONS shared)
else()
    vcpkg_list(APPEND CONFIGURE_OPTIONS no-shared no-module)
endif()

if(NOT "tools" IN_LIST FEATURES)
    vcpkg_list(APPEND CONFIGURE_OPTIONS no-apps)
endif()

if("weak-ssl-ciphers" IN_LIST FEATURES)
    vcpkg_list(APPEND CONFIGURE_OPTIONS enable-weak-ssl-ciphers)
endif()

if("ssl3" IN_LIST FEATURES)
    vcpkg_list(APPEND CONFIGURE_OPTIONS enable-ssl3)
    vcpkg_list(APPEND CONFIGURE_OPTIONS enable-ssl3-method)
endif()

if(DEFINED OPENSSL_USE_NOPINSHARED)
    vcpkg_list(APPEND CONFIGURE_OPTIONS no-pinshared)
endif()

if(OPENSSL_NO_AUTOLOAD_CONFIG)
    vcpkg_list(APPEND CONFIGURE_OPTIONS no-autoload-config)
endif()

if(VCPKG_TARGET_IS_WINDOWS AND NOT VCPKG_TARGET_IS_MINGW)
    include("${CMAKE_CURRENT_LIST_DIR}/windows/portfile.cmake")
    include("${CMAKE_CURRENT_LIST_DIR}/install-pc-files.cmake")
else()
    include("${CMAKE_CURRENT_LIST_DIR}/unix/portfile.cmake")
endif()

file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")

if (NOT "${VERSION}" MATCHES [[^([0-9]+)\.([0-9]+)\.([0-9]+)$]])
    message(FATAL_ERROR "Version regex did not match.")
endif()
set(OPENSSL_VERSION_MAJOR "${CMAKE_MATCH_1}")
set(OPENSSL_VERSION_MINOR "${CMAKE_MATCH_2}")
set(OPENSSL_VERSION_FIX "${CMAKE_MATCH_3}")
configure_file("${CMAKE_CURRENT_LIST_DIR}/vcpkg-cmake-wrapper.cmake.in" "${CURRENT_PACKAGES_DIR}/share/${PORT}/vcpkg-cmake-wrapper.cmake" @ONLY)

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE.txt")
